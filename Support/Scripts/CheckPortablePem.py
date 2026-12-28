# Copyright (c) Stefano Cristiano
# SPDX-License-Identifier: MIT
"""Exercise the public PEM fixture. Windows checks rejection only, never enrollment."""
import argparse
from contextlib import ExitStack
import http.client
import os
import re
import socket
from pathlib import Path
import ssl
import subprocess
import sys
import tempfile
import time
import uuid

ROOT = Path(__file__).resolve().parents[2]
BUILD = str(ROOT / ("SC.bat" if os.name == "nt" else "SC.sh"))
FIXTURES = ROOT / "Tests/Libraries/Https"


def fixture(name):
    source = (FIXTURES / "HttpsTestCertificate.h").read_text()
    return source.split(name + '[] = R"(', 1)[1].split(')"', 1)[0].encode("ascii")


def reject_legacy_peer(root, port):
    context = ssl.create_default_context(cafile=str(root))
    context.minimum_version = context.maximum_version = ssl.TLSVersion.TLSv1_2
    with socket.create_connection(("127.0.0.1", port), timeout=3) as tcp:
        try:
            with context.wrap_socket(tcp, server_hostname="localhost"):
                raise RuntimeError("TLS 1.3-only listener accepted TLS 1.2")
        except ssl.SSLCertVerificationError:
            raise
        except (ssl.SSLEOFError, ConnectionResetError):
            return
        except ssl.SSLError as error:
            if error.reason not in ("TLSV1_ALERT_PROTOCOL_VERSION", "SSLV3_ALERT_HANDSHAKE_FAILURE"):
                raise


def verify(root, chain, port, version, pairs, on_live=None):
    if sys.platform == "darwin" or not ssl.HAS_TLSv1_3:
        subprocess.run(["node", "Support/Scripts/PortablePemPeer.mjs",
                        str(root), str(chain), str(port), version, str(pairs)], check=True, timeout=8)
        return
    end = "-----END CERTIFICATE-----"
    leaf = ssl.PEM_cert_to_DER_cert(chain.read_text().split(end, 1)[0] + end)
    low, high = version.split("-") if "-" in version else (version, version)
    for pair in range(pairs):
        with ExitStack() as stack:
            clients = []
            for minimum, maximum in ((low, low), (high if pair == 0 else low, high)):
                context = ssl.create_default_context(cafile=str(root))
                context.minimum_version = getattr(ssl.TLSVersion, "TLSv" + minimum.replace(".", "_"))
                context.maximum_version = getattr(ssl.TLSVersion, "TLSv" + maximum.replace(".", "_"))
                context.set_alpn_protocols(["http/1.1"])
                tcp = stack.enter_context(socket.create_connection(("127.0.0.1", port), timeout=3))
                client = stack.enter_context(context.wrap_socket(
                    tcp, server_hostname="localhost", suppress_ragged_eofs=False))
                if client.version() != "TLSv" + maximum or client.getpeercert(binary_form=True) != leaf:
                    raise RuntimeError("Unexpected TLS version or leaf certificate")
                clients.append(client)
            if on_live and pair == pairs - 1:
                on_live()
            for client in clients:
                client.sendall(b"GET / HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n")
            for client in clients:
                with http.client.HTTPResponse(client) as response:
                    response.begin()
                    if response.status != 200 or response.read() != b"Hello over HTTPS\n":
                        raise RuntimeError("Unexpected response")
                # The server closes the full session. unwrap() also writes a reciprocal
                # alert, which can race TCP teardown on Windows. Require the peer's
                # close_notify instead: a bare TCP EOF raises SSLEOFError above.
                if client.recv(1):
                    raise RuntimeError("Unexpected application data after the response")


def soak(root, certificate, port, pairs):
    endpoint = ("127.0.0.1", port)
    with ExitStack() as stack:
        # All slots occupied plus one excess TCP connection. The excess peer
        # may be refused or wait in the backlog until a slot is released.
        stalled = []
        for _ in range(5):
            peer = stack.enter_context(socket.create_connection(endpoint, timeout=4))
            peer.sendall(b"\x16")
            stalled.append(peer)
        for peer in stalled:
            try:
                if peer.recv(1):
                    raise RuntimeError("Unexpected data on incomplete handshake")
            except ConnectionResetError:
                pass
    for _ in range(12):
        with socket.create_connection(endpoint, timeout=3) as peer:
            peer.sendall(b"\x16\x03")
        time.sleep(0.03)

    def sample():
        # Sample only the server, not the build tool or peer process.
        for path in Path("/proc").glob("[0-9]*/cmdline"):
            try:
                args = path.read_bytes().split(b"\0")
                if not args[0].endswith(b"BasicHttpsServer") or os.fsencode(f"--certificate={certificate}") not in args:
                    continue
                status = (path.parent / "status").read_text()
                rss = int(re.search(r"VmRSS:\s+(\d+)", status)[1])
                mapped = 0
                provider = False
                for line in (path.parent / "smaps").read_text().splitlines():
                    if re.match(r"^[0-9a-f]+-", line):
                        provider = bool(re.search(r"/lib(ssl|crypto|gnutls)\.so\.", line))
                    elif provider and line.startswith("Rss:"):
                        mapped += int(line.split()[1])
                return len(list((path.parent / "fd").iterdir())), rss, mapped
            except (PermissionError, FileNotFoundError, ProcessLookupError):
                continue
        raise RuntimeError("Cannot sample server process")

    samples = []
    live = []
    monitor = sys.platform.startswith("linux") and ssl.HAS_TLSv1_3
    batches = 10 if pairs > 120 else 5
    for batch in range(batches):
        verify(root, certificate, port, "1.2-1.3", pairs // batches,
               (lambda: live.append(sample())) if monitor else None)
        time.sleep(0.25)
        if monitor:
            samples.append(sample())
            print(f"After {(batch + 1) * 2 * pairs // batches} requests: (fds, RSS KiB, provider KiB) "
                  f"live {live[-1]} idle {samples[-1]}", flush=True)
    if samples:
        if any(not mapped or count < idle[0] + 2 for (count, _, mapped), idle in zip(live, samples)):
            raise RuntimeError("Expected a mapped provider and two additional peer descriptors")
        descriptors, rss, _ = zip(*samples)
        if max(descriptors) != min(descriptors) or max(rss) - min(rss) > 2048:
            raise RuntimeError("Resource growth after warmup")


def expect_rejection(command, *errors):
    failed = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                            timeout=30, text=True, errors="replace")
    if (failed.returncode == 0 or "Listening:" in failed.stdout or
            not any("Server TLS error: " + error in failed.stdout for error in errors)):
        raise RuntimeError(f"Expected rejection before listening ({errors}):\n" + failed.stdout)


def check_windows_rejections(command, key, version):
    # Never authorize creation or use a provisioned application name.
    key.write_bytes(fixture("HttpsTestPrivateKey"))
    expect_rejection(command, "Server PEM provisioning unavailable for this platform or policy")
    existing = command + [f"--identity-name=SC.PortablePem.{uuid.uuid4()}", "--existing-only"]
    expect_rejection(existing, "Cannot open the existing CurrentUser software signing key silently")
    key.write_bytes(fixture("HttpsTestWrongHostPrivateKey"))
    expect_rejection(existing, "Schannel borrowed identity public key does not match")
    print(f"TLS {version}: Windows rejected memory-only, missing binding and mismatched PEM before listening")


def check(args, directory, version):
    certificate = directory / "certificate.pem"
    key = directory / "key.pem"
    # This is public test material, never use it for an actual service.
    # Only the server gets the intermediate. A leaf-only response must fail.
    certificate.write_bytes((FIXTURES / "PortablePemChain.pem").read_bytes())
    command = [BUILD, "build", "run", "BasicHttpsServer", args.config, "--",
               f"--certificate={certificate}", f"--private-key={key}",
               f"--backend={args.backend}",
               f"--port={args.port}"]
    # The unpinned example must serve both versions without an explicit flag.
    if version != "1.2-1.3":
        command.append(f"--tls-version={version}")
    duration = 155 if args.endurance else 25 if args.soak else 5
    command.append(f"--seconds={duration}")
    if args.soak:
        command.append("--handshake-ms=1000")
    if args.policy != "memory":
        command.extend(["--identity-name=SC.PortablePem.v1", "--" + args.policy])
    if os.name == "nt" and args.backend == "auto":
        check_windows_rejections(command, key, version)
        return
    key.write_bytes(fixture("HttpsTestWrongHostPrivateKey"))
    expect_rejection(command, "Cannot pair the leaf certificate with the private key",
                     "GnuTLS server certificate setup failed",
                     "OpenSSL private key setup failed", "OpenSSL private key check failed")
    key.write_bytes(fixture("HttpsTestPrivateKey"))
    log = directory / "server.log"
    with log.open("wb") as out, subprocess.Popen(command, stdout=out, stderr=subprocess.STDOUT) as server:
        try:
            deadline = time.monotonic() + 30
            while b"Listening:" not in log.read_bytes():
                if server.poll() is not None or time.monotonic() > deadline:
                    raise RuntimeError("Server did not become ready")
                time.sleep(0.05)
            # More than four connections force slot reuse; both peers must be live before either GET.
            pairs = 25000 if args.endurance else 120 if args.soak else 3
            if version == "1.3":
                reject_legacy_peer(FIXTURES / "PortablePemRoot.pem", args.port)
            if args.soak:
                soak(FIXTURES / "PortablePemRoot.pem", certificate, args.port, pairs)
            else:
                verify(FIXTURES / "PortablePemRoot.pem", certificate, args.port, version, pairs)
            result = server.wait(timeout=duration + 7)
            metadata = log.read_text(errors="replace").replace("TLSv", "TLS")
            stopped = re.search(rf"Stopped: {pairs * 2} requests, (\d+) peer errors", metadata)
            if result or not stopped:
                raise RuntimeError("Server did not drain cleanly")
            if args.soak:
                # Network.framework and socket adapters have distinct timeout results.
                timeout = 44 if sys.platform == "darwin" and args.backend == "auto" else 59
                timeouts = metadata.count(f"Peer error: category 25 code {timeout}\n")
                if not 4 <= timeouts <= 5 or not timeouts <= int(stopped[1]) <= 17:
                    raise RuntimeError("Unexpected handshake timeout or peer error count")
            elif int(stopped[1]) != int(version == "1.3"):
                raise RuntimeError("Unexpected number of peer errors")
            expected = {"gnutls": "GnuTLS", "openssl": "OpenSSL3"}.get(args.backend)
            if args.backend == "auto" and sys.platform == "darwin":
                expected = "SecureTransport" if version == "1.2" else "Network.framework"
            if expected and log.read_bytes().count(f"TLS: {expected} / ".encode()) != pairs * 2:
                raise RuntimeError(f"Expected every connection to use {expected}")
            if version == "1.2-1.3":
                for negotiated in ("TLS1.2", "TLS1.3"):
                    if metadata.count(f" / {negotiated} / ") != pairs:
                        raise RuntimeError(f"Expected {pairs} requests using {negotiated}")
        finally:
            output = log.read_text(errors="replace")
            if args.soak:
                output = "\n".join(line for line in output.splitlines() if not line.startswith("TLS: "))
            print(output)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("config", choices=["Debug", "Release"])
    parser.add_argument("--backend", choices=["auto", "gnutls", "openssl"], default="auto")
    parser.add_argument("--port", type=int, default=18443, help="first of three consecutive loopback ports")
    parser.add_argument("--policy", choices=["memory", "existing-only", "allow-persistence"], default="memory")
    parser.add_argument("--soak", action="store_true", help="Exercise four-slot saturation, timeout, abort and reuse")
    parser.add_argument("--endurance", action="store_true", help="Linux: two 50,000-connection soak runs on one port")
    args = parser.parse_args()
    if args.endurance:
        if not sys.platform.startswith("linux") or not ssl.HAS_TLSv1_3:
            parser.error("Endurance requires Linux /proc and TLS 1.3")
        args.soak = True
    if args.soak and os.name == "nt" and args.backend != "openssl":
        parser.error("Use --backend openssl for Windows PEM soak checks")
    if os.name == "nt" and (args.policy != "memory" or args.backend not in ("auto", "openssl")):
        parser.error("Windows checks native rejection or explicit memory-only OpenSSL")
    os.chdir(ROOT)
    subprocess.run([BUILD, "build", "compile", "BasicHttpsServer", args.config], check=True)
    with tempfile.TemporaryDirectory() as tmp:
        # A native listener can outlive the first protocol's final connection.
        for version in (("1.2-1.3",) if args.soak else ("1.2", "1.3", "1.2-1.3")):
            check(args, Path(tmp), version)
            if args.endurance:
                check(args, Path(tmp), version)
            args.port += 1

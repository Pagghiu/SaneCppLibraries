# Copyright (c) Stefano Cristiano
# SPDX-License-Identifier: MIT
"""Run the same public test identity through BasicHttpsServer on each host."""
import argparse
import http.client
import os
import socket
from pathlib import Path
import ssl
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parents[2]
BUILD = str(ROOT / ("SC.bat" if os.name == "nt" else "SC.sh"))


def fixture(name):
    source = (ROOT / "Tests/Libraries/Https/HttpsTestCertificate.h").read_text()
    return source.split(name + '[] = R"(', 1)[1].split(')"', 1)[0].encode("ascii")


def verify(certificate, port, version):
    if not ssl.HAS_TLSv1_3:
        subprocess.run(["node", "Support/Scripts/PortablePemPeer.mjs",
                        str(certificate), str(port), version], check=True, timeout=8)
        return
    context = ssl.create_default_context(cafile=str(certificate))
    context.minimum_version = context.maximum_version = getattr(ssl.TLSVersion, "TLSv" + version.replace(".", "_"))
    context.set_alpn_protocols(["http/1.1"])
    for _ in range(2):
        tcp = socket.create_connection(("127.0.0.1", port), timeout=3)
        with context.wrap_socket(tcp, server_hostname="localhost") as client:
            if client.version() != "TLSv" + version:
                raise RuntimeError("Wrong TLS version")
            client.sendall(b"GET / HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n")
            response = http.client.HTTPResponse(client)
            response.begin()
            if response.status != 200 or response.read() != b"Hello over HTTPS\n":
                raise RuntimeError("Unexpected response")
            client.unwrap().close()


def check(args, directory, version):
    certificate = directory / "certificate.pem"
    key = directory / "key.pem"
    # This is public test material, never use it for an actual service.
    certificate.write_bytes(fixture("HttpsTestAppleCertificate"))
    key.write_bytes(fixture("HttpsTestPrivateKey"))
    command = [BUILD, "build", "run", "BasicHttpsServer", args.config, "--",
               f"--certificate={certificate}", f"--private-key={key}",
               f"--tls-version={version}", f"--backend={args.backend}",
               f"--port={args.port}", "--seconds=5"]
    log = directory / "server.log"
    with log.open("wb") as out, subprocess.Popen(command, stdout=out, stderr=subprocess.STDOUT) as server:
        try:
            deadline = time.monotonic() + 30
            while b"Listening:" not in log.read_bytes():
                if server.poll() is not None or time.monotonic() > deadline:
                    raise RuntimeError("Server did not become ready")
                time.sleep(0.05)
            verify(certificate, args.port, version)
            if server.wait(timeout=12) or b"Stopped: 2 requests, 0 peer errors" not in log.read_bytes():
                raise RuntimeError("Server did not drain cleanly")
        finally:
            print(log.read_text(errors="replace"))


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("config", choices=["Debug", "Release"])
    parser.add_argument("--backend", choices=["auto", "gnutls", "openssl"], default="auto")
    parser.add_argument("--port", type=int, default=18443)
    args = parser.parse_args()
    os.chdir(ROOT)
    subprocess.run([BUILD, "build", "compile", "BasicHttpsServer", args.config], check=True)
    with tempfile.TemporaryDirectory() as tmp:
        for version in ("1.2", "1.3"):
            check(args, Path(tmp), version)

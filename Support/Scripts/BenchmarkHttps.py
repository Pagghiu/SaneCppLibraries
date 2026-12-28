#!/usr/bin/env python3
"""Linux loopback benchmark. Compile BasicHttpsServer Release with Capacity = 1000 first."""
import argparse
import contextlib
import http.client
import os
from pathlib import Path
import socket
import ssl
import subprocess
import tempfile
import time

from CheckPortablePem import BUILD, FIXTURES, fixture


def sample(proc):
    rss = next(line for line in (proc / "smaps_rollup").read_text().splitlines() if line.startswith("Rss:"))
    return len(list((proc / "fd").iterdir())), int(rss.split()[1])


def measure(proc, port):
    context = ssl.create_default_context(cafile=str(FIXTURES / "PortablePemRoot.pem"))
    context.minimum_version = context.maximum_version = ssl.TLSVersion.TLSv1_3
    idle = sample(proc)
    print("idle (fds, KiB)", idle)

    def batch(count):
        times = []
        peers = []
        with contextlib.ExitStack() as stack:
            for _ in range(count):
                tcp = stack.enter_context(socket.create_connection(("127.0.0.1", port), timeout=5))
                tcp.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
                start = time.perf_counter()
                peer = context.wrap_socket(tcp, server_hostname="localhost", suppress_ragged_eofs=False)
                times.append(1000 * (time.perf_counter() - start))
                stack.enter_context(peer)
                if peer.session_reused:
                    raise RuntimeError("Unexpected session resumption")
                peers.append(peer)
            live = sample(proc) if count > 1 else None
            if live and live[0] != idle[0] + count:
                raise RuntimeError(f"Expected {count} simultaneous peers: {idle} -> {live}")
            start = time.perf_counter()
            for peer in peers:
                peer.sendall(b"GET / HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n")
            for peer in peers:
                with http.client.HTTPResponse(peer) as response:
                    response.begin()
                    if response.status != 200 or response.read() != b"Hello over HTTPS\n" or peer.recv(1):
                        raise RuntimeError("Incorrect response or trailing data")
            rate = count / (time.perf_counter() - start)
        return sorted(times), live, rate

    start = time.perf_counter()
    for _ in range(100):
        batch(1)
    print("serial requests/s", round(100 / (time.perf_counter() - start)))
    for count in (100, 1000):
        times, live, rate = batch(count)
        time.sleep(0.2)
        drained = sample(proc)
        print(f"{count} handshake p50/p95 ms {times[count//2]:.3f}/{times[count*95//100]:.3f} "
              f"established requests/s {rate:.0f} live {live} drained {drained}", flush=True)
        if drained[0] != idle[0]:
            raise RuntimeError("Descriptors did not recover")


def run(directory, backend, port):
    chain = directory / "chain.pem"
    chain.write_bytes((FIXTURES / "PortablePemChain.pem").read_bytes())
    key = directory / "key.pem"
    key.write_bytes(fixture("HttpsTestPrivateKey"))
    command = [BUILD, "build", "run", "BasicHttpsServer", "Release", "--",
               f"--certificate={chain}", f"--private-key={key}", "--tls-version=1.2-1.3",
               f"--backend={backend}", f"--port={port}", "--seconds=15"]
    log = directory / "server.log"
    with log.open("wb") as out, subprocess.Popen(command, stdout=out, stderr=subprocess.STDOUT) as server:
        deadline = time.monotonic() + 30
        while "Listening:" not in log.read_text():
            if server.poll() is not None or time.monotonic() > deadline:
                raise RuntimeError(log.read_text())
            time.sleep(0.05)
        if "1000 connection slots" not in log.read_text():
            raise RuntimeError("Recompile with Capacity = 1000")
        print(backend, next(line for line in log.read_text().splitlines() if "Storage bytes:" in line))
        matches = []
        for path in Path("/proc").glob("[0-9]*/cmdline"):
            try:
                args = path.read_bytes().split(b"\0")
                if args[0].endswith(b"BasicHttpsServer") and os.fsencode(command[6]) in args:
                    matches.append(path.parent)
            except (PermissionError, FileNotFoundError, ProcessLookupError):
                continue
        proc, = matches
        measure(proc, port)
        if server.wait(timeout=20) or "Stopped: 1200 requests, 0 peer errors" not in log.read_text():
            raise RuntimeError(log.read_text()[-1500:])


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", type=int, default=22443)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        for index, provider in enumerate(("gnutls", "openssl")):
            run(Path(tmp), provider, args.port + index)

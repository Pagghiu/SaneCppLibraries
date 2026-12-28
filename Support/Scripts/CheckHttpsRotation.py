#!/usr/bin/env python3
# Copyright (c) Stefano Cristiano
# SPDX-License-Identifier: MIT
"""Exercise socket identity rotation. On Windows run inside the IncludeRenewal fixture."""
import argparse
import http.client
import os
from pathlib import Path
import select
import socket
import ssl
import subprocess
import sys
import tempfile
import time

if os.name == "nt":
    # The embedded Python distribution does not search the script directory.
    BUILD = str(Path(__file__).resolve().parents[2] / "SC.bat")
else:
    from CheckPortablePem import BUILD, fixture


def connect(port, new=False, pause=False, legacy=False):
    if os.name == "nt":
        name = "localhost"
        context = ssl.create_default_context(cafile=os.environ["SC_TLS_BORROWED_ROOT_PEM"])
        expected = Path(os.environ["SC_TLS_RENEWED_LEAF_DER" if new else "SC_TLS_BORROWED_LEAF_DER"]).read_bytes()
    else:
        name = "api.localhost" if new else "localhost"
        leaf = fixture("HttpsTestWrongHostCertificate" if new else "HttpsTestAppleCertificate").decode()
        expected = ssl.PEM_cert_to_DER_cert(leaf)
        context = ssl.create_default_context(cadata=leaf)
    context.minimum_version = context.maximum_version = (
        ssl.TLSVersion.TLSv1_2 if legacy or sys.platform == "darwin" else ssl.TLSVersion.TLSv1_3)
    tcp = socket.create_connection(("127.0.0.1", port), timeout=2)
    peer = context.wrap_socket(tcp, server_hostname=name, do_handshake_on_connect=not pause,
                               suppress_ragged_eofs=False)
    if pause:
        peer.setblocking(False)
        try:
            peer.do_handshake()
        except ssl.SSLWantReadError:
            if not select.select([peer], [], [], 2)[0]:
                raise RuntimeError("Server did not start handshake")
        else:
            raise RuntimeError("Handshake did not pause")
        peer.settimeout(2)
    peer.expected_leaf = expected
    return peer


def request(peer):
    if peer.getpeercert(binary_form=True) != peer.expected_leaf:
        raise RuntimeError("Incorrect certificate generation")
    peer.sendall(b"GET / HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n")
    with http.client.HTTPResponse(peer) as response:
        response.begin()
        if response.status != 200 or response.read() != b"ok" or peer.recv(1):
            raise RuntimeError("Incorrect response")


def exercise(port):
    with connect(port) as established, connect(port, pause=True) as pending:
        with connect(port) as first:
            request(first)  # Reject mismatched pair.
        with socket.create_connection(("127.0.0.1", port), timeout=5) as stalled:
            stalled.sendall(b"\x16")
            with connect(port, legacy=True) as second:
                request(second)  # Switch while three peers still borrow the original.
            pending.do_handshake()
            with connect(port, new=True, legacy=True) as fresh:
                request(fresh)
            request(pending)
            request(established)
            # The last old peer must retire even without a complete ClientHello.
            if stalled.recv(1):
                raise RuntimeError("Unexpected reply to partial handshake")
    with connect(port, new=True) as current:
        request(current)
    with connect(port) as restored:
        request(restored)


def run(config, offset, section):
    command = [BUILD, "build", "run", "SCTest", config, "--", "--test", "HttpsTest",
               "--test-section", section, "--port-offset", str(offset)]
    with tempfile.TemporaryDirectory() as tmp:
        log = Path(tmp) / "server.log"
        with log.open("wb") as out, subprocess.Popen(command, stdout=out, stderr=subprocess.STDOUT) as server:
            try:
                deadline = time.monotonic() + 20
                while "Rotation ready" not in log.read_text():
                    if server.poll() is not None or time.monotonic() > deadline:
                        raise RuntimeError("Server did not become ready")
                    time.sleep(0.03)
                exercise(9075 + offset)
                if server.wait(timeout=10) or "TOTAL Succeeded" not in log.read_text():
                    raise RuntimeError("Rotation checks failed")
            except Exception:
                server.wait(timeout=12)
                print(log.read_text())
                raise
    print(section, "passed")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("config", choices=["Debug", "Release"])
    parser.add_argument("--offset", type=int, default=5400)
    args = parser.parse_args()
    subprocess.run([BUILD, "build", "compile", "SCTest", args.config], check=True)
    run(args.config, args.offset, "live HTTPS identity rotation")
    if sys.platform == "linux":
        run(args.config, args.offset + 1, "live HTTPS OpenSSL identity rotation")

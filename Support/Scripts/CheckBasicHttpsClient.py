#!/usr/bin/env python3
# Copyright (c) Stefano Cristiano
# SPDX-License-Identifier: MIT
"""Run the public HTTPS client against an independent TLS 1.3 peer."""
import argparse
from pathlib import Path
import socket
import ssl
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
from CheckPortablePem import BUILD, ROOT, FIXTURES, fixture


def exercise(context, command, root, trusted):
    with socket.socket() as listener:
        listener.bind(("127.0.0.1", 0))
        listener.listen()
        listener.settimeout(12)
        url = f"https://localhost:{listener.getsockname()[1]}/test"
        with tempfile.TemporaryFile() as log, subprocess.Popen(
                command + [url, str(root)], stdout=log, stderr=subprocess.STDOUT) as client:
            request = b""
            try:
                with listener.accept()[0] as tcp:
                    listener.close()
                    tcp.settimeout(5)
                    try:
                        with context.wrap_socket(tcp, server_side=True) as peer:
                            while b"\r\n\r\n" not in request and len(request) < 8192:
                                data = peer.recv(4096)
                                if not data:
                                    break
                                request += data
                            if trusted and request.startswith(b"GET /test HTTP/1.1\r\n"):
                                peer.sendall(b"HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: 12\r\n\r\nSC-verified!")
                    except (ssl.SSLError, ConnectionResetError):
                        if trusted:
                            raise
                code = client.wait(timeout=20)
                log.seek(0)
                output = log.read()
                if trusted:
                    if code or output.count(b"SC-verified!") != 1 or b"HTTP status: 200" not in output:
                        raise RuntimeError("Missing authenticated response")
                elif not code or request or b"HTTP status:" in output or b"Request timed out" in output:
                    raise RuntimeError("Untrusted request did not fail closed")
            except Exception:
                client.wait(timeout=20)
                log.seek(0)
                print(log.read().decode(errors="replace"))
                raise


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("config", choices=["Debug", "Release"])
    parser.add_argument("--standalone", action="store_true")
    args = parser.parse_args()
    target = "BasicHttpsClient"
    if args.standalone:
        target = "SCSingleFileLibs:Test_BasicHttpsClient"
        source = ROOT / "_Build/_SingleFileLibrariesTest/Test_BasicHttpsClient.cpp"
        example = ROOT / "Examples/BasicHttpsClient/BasicHttpsClient.cpp"
        # Match the generated no-C++-runtime test harness, replacing its empty main.
        harness = source.with_name("Test_SaneCppHttpsStandalone.cpp").read_bytes()
        shims, marker, _ = harness.partition(b'#include "SaneCppHttpsStandalone.h"')
        if not marker:
            raise RuntimeError("Missing standalone harness")
        probe = source.with_name("Test_TlsConsumer.cpp")
        probe.write_bytes(shims + Path(__file__).with_name("TlsStandalone.cpp").read_bytes())
        for action in ("compile", "run"):
            subprocess.run([BUILD, "build", action, "SCSingleFileLibs:Test_TlsConsumer", args.config], check=True)
        source.write_bytes(shims + b"#define SC_EXAMPLE_STANDALONE 1\n" + example.read_bytes())
    subprocess.run([BUILD, "build", "compile", target, args.config], check=True)
    command = [BUILD, "build", "run", target, args.config, "--"]
    with tempfile.TemporaryDirectory() as tmp:
        key = Path(tmp) / "key.pem"
        key.write_bytes(fixture("HttpsTestPrivateKey"))
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.minimum_version = ssl.TLSVersion.TLSv1_3
        chain = FIXTURES / "PortablePemChain.pem"
        root = FIXTURES / "PortablePemRoot.pem"
        if sys.platform == "darwin":
            chain = root = Path(tmp) / "localhost.pem"
            chain.write_bytes(fixture("HttpsTestAppleCertificate"))
        context.load_cert_chain(chain, key)
        exercise(context, command, root, True)
        unrelated = Path(tmp) / "unrelated.pem"
        unrelated.write_bytes(fixture("HttpsTestWrongHostCertificate"))
        exercise(context, command, unrelated, False)
    print(target, "verified response and untrusted rejection passed")


if __name__ == "__main__":
    main()

# Copyright (c) Stefano Cristiano
# SPDX-License-Identifier: MIT
import argparse
from pathlib import Path
import socket
import subprocess
import tempfile


def main():
    parser = argparse.ArgumentParser(description="Run the independent OpenSSL side of the Schannel KeyUpdate matrix.")
    parser.add_argument("peer", type=Path, help="path to the compiled OpenSslPeer")
    parser.add_argument("--openssl", default="openssl", help="OpenSSL 3 command")
    parser.add_argument("--port", type=int, default=24989)
    args = parser.parse_args()
    suites = ("TLS_AES_128_GCM_SHA256", "TLS_AES_256_GCM_SHA384")
    with tempfile.TemporaryDirectory() as directory, socket.socket() as listener:
        cert, key = (str(Path(directory) / name) for name in ("cert.pem", "key.pem"))
        subprocess.run(
            [args.openssl, "req", "-x509", "-newkey", "rsa:2048", "-noenc", "-days", "1",
             "-subj", "/CN=localhost", "-addext", "subjectAltName=DNS:localhost", "-out", cert, "-keyout", key],
            check=True,
        )
        listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        listener.bind(("127.0.0.1", args.port))
        listener.listen(1)
        listener.settimeout(90)
        for role in ("client", "server"):
            for suite in suites:
                print(f"Waiting for Schannel {role}, {suite}, loopback port {listener.getsockname()[1]}", flush=True)
                connection, _ = listener.accept()
                with connection:
                    command = [str(args.peer.resolve()), suite]
                    if role == "client":
                        command.extend((cert, key))
                    subprocess.run(command, stdin=connection, check=True, timeout=20)


if __name__ == "__main__":
    main()

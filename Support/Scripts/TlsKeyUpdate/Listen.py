# Copyright (c) Stefano Cristiano
# SPDX-License-Identifier: MIT
import argparse
import os
from pathlib import Path
import socket
import subprocess
import tempfile
import time


def run_peer(command, connection):
    if os.name == "nt":
        with subprocess.Popen(command, stdin=subprocess.PIPE) as peer:
            try:
                peer.communicate(connection.share(peer.pid), timeout=20)
            finally:
                if peer.poll() is None:
                    peer.kill()
            if peer.returncode:
                raise subprocess.CalledProcessError(peer.returncode, command)
    else:
        subprocess.run(command, stdin=connection, check=True, timeout=20)


def run_matrix(args, listener, cert, key, runner):
    for role in ("client", "server"):
        for suite in ("TLS_AES_128_GCM_SHA256", "TLS_AES_256_GCM_SHA384"):
            print(f"Waiting for Schannel {role}, {suite}, loopback port {listener.getsockname()[1]}", flush=True)
            deadline = time.monotonic() + 90
            while True:
                try:
                    connection, _ = listener.accept()
                    break
                except socket.timeout:
                    if runner is not None and runner.poll() is not None:
                        raise RuntimeError(f"Schannel runner exited early ({runner.returncode})") from None
                    if time.monotonic() >= deadline:
                        raise
            with connection:
                command = [str(args.peer.resolve()), suite]
                if role == "client":
                    command.extend((cert, key))
                run_peer(command, connection)


def main():
    parser = argparse.ArgumentParser(description="Run the independent OpenSSL side of the Schannel KeyUpdate matrix.")
    parser.add_argument("peer", type=Path, help="path to the compiled OpenSslPeer")
    parser.add_argument("--openssl", default="openssl", help="OpenSSL 3 command")
    parser.add_argument("--port", type=int, default=24989)
    parser.add_argument("--pump", type=Path, help="start the local Windows Schannel pump via RunSchannel.ps1")
    args = parser.parse_args()
    if args.pump and os.name != "nt":
        parser.error("--pump requires Windows")
    with tempfile.TemporaryDirectory() as directory, socket.socket() as listener:
        cert, key = (str(Path(directory) / name) for name in ("cert.pem", "key.pem"))
        subprocess.run(
            [args.openssl, "req", "-x509", "-newkey", "rsa:2048", "-noenc", "-days", "1",
             "-subj", "/CN=localhost", "-addext", "subjectAltName=DNS:localhost",
             # Exercise a large Certificate message within the 16 KiB receive bound.
             "-addext", "nsComment=" + "A" * 10000, "-out", cert, "-keyout", key],
            check=True, timeout=20,
        )
        listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        listener.bind(("127.0.0.1", args.port))
        listener.listen(1)
        listener.settimeout(1)
        if args.pump is None:
            run_matrix(args, listener, cert, key, None)
        else:
            script = Path(__file__).with_name("RunSchannel.ps1").resolve()
            command = ["pwsh", "-NoProfile", "-File", str(script), "-Pump", str(args.pump.resolve()),
                       "-Port", str(listener.getsockname()[1])]
            with subprocess.Popen(command) as runner:
                try:
                    run_matrix(args, listener, cert, key, runner)
                    if runner.wait(timeout=30):
                        raise subprocess.CalledProcessError(runner.returncode, command)
                finally:
                    # Refuse further connections and let the fixture finish cleaning up its key.
                    listener.close()
                    if runner.poll() is None:
                        try:
                            runner.wait(timeout=20)
                        except subprocess.TimeoutExpired:
                            runner.kill()


if __name__ == "__main__":
    main()

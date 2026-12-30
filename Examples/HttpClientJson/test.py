# Copyright (c) Stefano Cristiano
# SPDX-License-Identifier: MIT
"""Run the compiled HttpClientJson example against deterministic loopback replies."""
import argparse
from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path
import subprocess
import sys
import threading

PROFILE = b'{"scores":[12,18],"active":true}'
# Route, HTTP status, body, expected diagnostic or output, expected success.
CASES = [
    ("profile", 200, PROFILE, "Second score: 18, active: yes", True),
    ("exact", 200, PROFILE.ljust(4096), "Second score: 18, active: yes", True),
    ("overflow", 200, PROFILE.ljust(4097), "Response exceeds 4096 bytes", False),
    ("unavailable", 503, b"temporarily unavailable", "Expected HTTP 200, received 503", False),
    ("malformed", 200, PROFILE + b"!", "Invalid JSON at byte 32", False),
    ("missing", 200, b'{"scores":[1,2]}', "Missing field active", False),
    ("wrong", 200, b'{"scores":[1,"2"],"active":false}', "Invalid value for scores[1]", False),
    ("tokens", 200, b"[" + b"0," * 63 + b"0]", "Need at least 65 tokens", False),
    ("depth", 200, b"[" * 8 + b"0" + b"]" * 8, "Need depth of at least 9", False),
]


class Fixture(BaseHTTPRequestHandler):
    def do_GET(self):
        for route, status, body, _, _ in CASES:
            if self.path == "/" + route:
                self.send_response(status)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)
                return
        self.send_error(404)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("config", choices=["Debug", "Release"], nargs="?", default="Debug")
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[2]
    wrapper = "SC.bat" if sys.platform == "win32" else "SC.sh"
    with HTTPServer(("127.0.0.1", 0), Fixture) as server:
        worker = threading.Thread(target=server.serve_forever)
        worker.start()
        try:
            for route, _, _, expected, success in CASES:
                url = f"http://127.0.0.1:{server.server_port}/{route}"
                result = subprocess.run(
                    [str(root / wrapper), "build", "run", "HttpClientJson", args.config, "--", url],
                    cwd=root, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=30,
                )
                if (result.returncode == 0) != success or expected.encode() not in result.stdout:
                    sys.stdout.buffer.write(result.stdout)
                    raise SystemExit(f"{route}: expected {expected!r}, got exit {result.returncode}")
                print(f"{route}: {expected}")
        finally:
            server.shutdown()
            worker.join()


if __name__ == "__main__":
    main()

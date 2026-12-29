#!/usr/bin/env python3
# Copyright (c) Stefano Cristiano
# SPDX-License-Identifier: MIT
"""Check staged networking headers, then exercise the four standalone consumers."""
import argparse
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
HEADERS = ROOT / "_Build/_SingleFileLibraries"


def check_headers(directory):
    for library in ("Http", "HttpClient", "Tls", "Https"):
        for suffix in ("", "Standalone"):
            path = directory / f"SaneCpp{library}{suffix}.h"
            if not path.is_file():
                raise SystemExit(f"Missing release header: {path}")
            with path.open(encoding="utf-8") as header:
                if f"// {path.name} - " not in header.read(512):
                    raise SystemExit(f"Empty or mismatched release header: {path}")
    print("All eight networking headers present:", directory, flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check-only", type=Path, metavar="DIR",
                        help="Check a staged release directory without building or running consumers")
    args = parser.parse_args()
    check_headers(args.check_only or HEADERS)
    if not args.check_only:
        for command in (["Tests/Libraries/HttpClient/run-single-file.py", "--standalone"],
                        ["Support/Scripts/CheckBasicHttpsClient.py", "Release", "--standalone"]):
            subprocess.run([sys.executable, *command], cwd=ROOT, check=True, timeout=240)

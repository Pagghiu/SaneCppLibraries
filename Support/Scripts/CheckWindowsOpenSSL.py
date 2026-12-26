# Copyright (c) Stefano Cristiano
# SPDX-License-Identifier: MIT
"""Exercise app-local x64 OpenSSL in an isolated Native MSVC output directory."""
import argparse
from contextlib import ExitStack
import hashlib
import io
import os
from pathlib import Path
import re
import subprocess
import sys
import urllib.request
import zipfile

ROOT = Path(__file__).resolve().parents[2]
URL = "https://github.com/git-for-windows/git/releases/download/v2.53.0.windows.1/MinGit-2.53.0-64-bit.zip"
SHA256 = "82b562c918ec87b2ef5316ed79bb199e3a25719bb871a0f10294acf21ebd08cd"


def section(config, name, minimum):
    result = subprocess.run(["SC.bat", "build", "run", "SCTest", config, "--",
                             "--test", "TlsTest", "--test-section", name],
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=120)
    sys.stdout.buffer.write(result.stdout)
    result.check_returncode()
    count = re.search(rb"TOTAL Succeeded = (\d+)", result.stdout)
    if not count or int(count[1]) < minimum:
        raise RuntimeError(f"Missing assertions in {name}")


def check(config, archive, soak):
    for target in ("SCTest", "BasicHttpsServer"):
        subprocess.run(["SC.bat", "build", "compile", target, config], check=True)
    directory = ROOT / "_Build/_Outputs" / f"windows-x86_64-Native-msvc-{config}"
    crypto = directory / "libcrypto-3-x64.dll"
    ssl = directory / "libssl-3-x64.dll"
    if crypto.exists() or ssl.exists() or not (directory / "SCTest.exe").is_file():
        raise RuntimeError("Requires a clean x64 output directory without staged DLLs")

    def stage(stack, path, data):
        with path.open("xb") as stream:
            stack.callback(path.unlink)
            stream.write(data)

    missing = "Windows missing OpenSSL3 runtime"
    section(config, missing, 5)
    with ExitStack() as stack:
        stage(stack, crypto, archive.read("mingw64/bin/" + crypto.name))
        section(config, missing, 5)
        with ExitStack() as invalid:
            stage(invalid, ssl, b"Not a Windows image")
            section(config, missing, 5)
        stage(stack, ssl, archive.read("mingw64/bin/" + ssl.name))
        section(config, "Windows explicit OpenSSL3 runtime", 6)
        section(config, "Private CA verification matrix", 220)
        section(config, "OpenSSL3 client and server negotiate TLS 1.3", 8)
        section(config, "OpenSSL3 rejects a trusted server with the wrong hostname", 4)
        subprocess.run([sys.executable, "Support/Scripts/CheckPortablePem.py", config,
                        "--backend", "openssl", "--port", "21840", *(["--soak"] if soak else [])],
                       check=True, timeout=180)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("config", choices=["Debug", "Release"])
    parser.add_argument("--archive", type=Path, help="Local copy of the pinned MinGit archive")
    parser.add_argument("--soak", action="store_true", help="Run the saturation test instead of the version matrix")
    args = parser.parse_args()
    if args.archive:
        data = args.archive.read_bytes()
    else:
        with urllib.request.urlopen(URL, timeout=60) as response:
            data = response.read()
    if hashlib.sha256(data).hexdigest() != SHA256:
        raise RuntimeError("Unexpected MinGit archive digest")
    os.chdir(ROOT)
    with zipfile.ZipFile(io.BytesIO(data)) as package:
        check(args.config, package, args.soak)

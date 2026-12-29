# Copyright (c) Stefano Cristiano
# SPDX-License-Identifier: MIT
"""Compile a generated-header client, exercise bounded GET and reject an untrusted HTTPS peer."""
import argparse
import http.server
import os
from pathlib import Path
import socket
import ssl
import subprocess
import sys
import threading
from urllib.parse import urlsplit

ROOT = Path(__file__).resolve().parents[3]
TARGET = "SCSingleFileLibs:Test_HttpClientConsumer"


def prepare(standalone):
    scripts = ROOT / "Support/SingleFileLibs/python"
    if not standalone:
        subprocess.run([sys.executable, scripts / "amalgamate_single_file_libs.py"], cwd=ROOT, check=True)
    sys.path.insert(0, str(scripts))
    sys.dont_write_bytecode = True
    from amalgamate_single_file_libs import write_test_runtime_shims

    for library in (("HttpClient", "Http") if standalone else ("HttpClient",)):
        source = ROOT / f"Tests/Fixtures/{library}/SingleFile.cpp"
        target = ROOT / f"_Build/_SingleFileLibrariesTest/Test_{library}Consumer.cpp"
        with target.open("w", encoding="utf-8") as output:
            write_test_runtime_shims(output, f"SaneCpp{library}.h")
            if standalone:
                output.write("#define SC_EXAMPLE_STANDALONE 1\n")
            output.write(source.read_text(encoding="utf-8"))


def build(action, *args, target=TARGET):
    wrapper = "SC.bat" if os.name == "nt" else "SC.sh"
    subprocess.run([ROOT / wrapper, "build", action, target, "Release", *args], cwd=ROOT, check=True, timeout=120)


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def do_GET(self):
        data = b"single-file-client" * 100
        self.send_response(200)
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Connection", "close")
        self.end_headers()
        self.wfile.write(data)


class Server(http.server.HTTPServer):
    tls_context = None
    hello_seen = False
    received_http = False
    peer_error = None

    def observe_hello(self, peer, name, context):
        self.hello_seen = True

    def finish_request(self, request, client_address):
        request.settimeout(5)
        if self.tls_context is None:
            return super().finish_request(request, client_address)
        # A native client can finish the TLS handshake before rejecting the
        # chain. No application byte may reach this untrusted server.
        try:
            with self.tls_context.wrap_socket(request, server_side=True) as peer:
                self.received_http |= bool(peer.recv(1))
        except (ssl.SSLError, ConnectionResetError):
            pass

    def handle_error(self, request, client_address):
        self.peer_error = sys.exc_info()[1]


def transfer(tls, target=TARGET):
    with Server(("127.0.0.1", 0), Handler) as server:
        args = []
        if tls:
            certs = ROOT / "Tools/Support/FilCTLSFixture"
            context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
            context.load_cert_chain(certs / "server.pem", certs / "server-key.pem")
            context.set_servername_callback(server.observe_hello)
            server.tls_context = context
            args.append("reject")
        server_thread = threading.Thread(target=server.serve_forever)
        server_thread.start()
        try:
            scheme = "https" if tls else "http"
            build("run", "--", f"{scheme}://localhost:{server.server_port}/", *args, target=target)
        finally:
            server.shutdown()
            server_thread.join()
        if server.peer_error:
            raise server.peer_error
        if tls and (not server.hello_seen or server.received_http):
            raise RuntimeError("Expected a TLS ClientHello and no HTTP bytes at the untrusted peer")


def verify_host_pair(trusted_url, wrong_url):
    # A failed GET alone could be a DNS, connection or issuer failure. Require matching
    # leaves and a name-only verification error on an independent connection.
    good, wrong = map(urlsplit, (trusted_url, wrong_url))
    if any(url.scheme != "https" or not url.hostname for url in (good, wrong)) or good.hostname == wrong.hostname:
        raise ValueError("Expected two HTTPS URLs with distinct hostnames")

    def leaf(url, check_name=True):
        context = ssl.create_default_context()
        context.check_hostname = check_name  # Chain verification remains mandatory in this control probe.
        with socket.create_connection((url.hostname, url.port or 443), timeout=10) as sock:
            with context.wrap_socket(sock, server_hostname=url.hostname) as peer:
                return peer.getpeercert(binary_form=True)

    if leaf(good) != leaf(wrong, check_name=False):
        raise RuntimeError("The endpoints presented different leaf certificates")
    try:
        leaf(wrong)
    except ssl.SSLCertVerificationError as error:
        if error.verify_code != 62:  # OpenSSL X509_V_ERR_HOSTNAME_MISMATCH
            raise
        print("Control confirmed a trusted chain and a hostname mismatch", flush=True)
        return
    raise RuntimeError("The second hostname matched the certificate")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--standalone", action="store_true",
                        help="Use already generated standalone headers and also exercise Http")
    parser.add_argument("--prepare-only", action="store_true", help="Stage the consumer for a guest build")
    parser.add_argument("--trusted-url", help="Optional trusted HTTPS URL returning a small, stable 200 response")
    parser.add_argument("--wrong-host-url", help="HTTPS endpoint serving the same leaf under a mismatched DNS name")
    options = parser.parse_args()
    if options.wrong_host_url and not options.trusted_url:
        parser.error("--wrong-host-url requires --trusted-url")
    prepare(options.standalone)
    if not options.prepare_only:
        build("compile")
        transfer(False)
        transfer(True)
        if options.standalone:
            http = "SCSingleFileLibs:Test_HttpConsumer"
            build("compile", target=http)
            transfer(False, target=http)
        if options.trusted_url:
            build("run", "--", options.trusted_url)
        if options.wrong_host_url:
            verify_host_pair(options.trusted_url, options.wrong_host_url)
            build("run", "--", options.wrong_host_url, "reject")

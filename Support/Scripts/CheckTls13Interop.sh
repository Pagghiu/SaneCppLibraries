#!/bin/sh
set -eu
umask 077

SCRIPT_DIR=$(cd -- "$(dirname -- "$0")" 2>/dev/null && pwd)
REPO_ROOT=$(cd -- "$SCRIPT_DIR/../.." 2>/dev/null && pwd)
CONFIGURATION=${1:-Debug}
PORT_OFFSET=${SC_HTTPS_INTEROP_PORT_OFFSET:-700}
if [ "$(uname -s)" != Linux ]; then
    echo "This TLS 1.3 interoperability matrix requires Linux." >&2
    exit 1
fi
EVIDENCE=$(mktemp -d "${TMPDIR:-/tmp}/sc-tls13-interop.XXXXXX")
SERVER_PID=
cleanup()
{
    if [ -n "$SERVER_PID" ]; then
        kill "$SERVER_PID" 2>/dev/null || true
        wait "$SERVER_PID" 2>/dev/null || true
    fi
    echo "Retained public-fixture evidence: $EVIDENCE"
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM
cd "$REPO_ROOT"
openssl version >"$EVIDENCE/openssl-version.txt"
curl --version >"$EVIDENCE/curl-version.txt"
sha256sum "$SCRIPT_DIR/CheckTls13Interop.sh" "$SCRIPT_DIR/CheckHttpsIndependentClients.sh" \
    "$REPO_ROOT/Libraries/Tls/"*.cpp "$REPO_ROOT/Libraries/Tls/Internal/"*.inl "$REPO_ROOT/Tests/Libraries/Tls/TlsTest.cpp" \
    "$REPO_ROOT/Tests/Libraries/Https/HttpsTest.cpp" >"$EVIDENCE/target-sources.sha256"
if git rev-parse HEAD >"$EVIDENCE/commit.txt" 2>/dev/null; then
    git diff --binary >"$EVIDENCE/uncommitted.patch"
else
    # Shared worktree .git paths can refer to the host rather than this VM.
    printf '%s\n' "${SC_TLS13_SOURCE_COMMIT:?Set the host source commit for a mapped worktree}" >"$EVIDENCE/commit.txt"
    cp "${SC_TLS13_SOURCE_PATCH:?Supply the host working-tree patch}" "$EVIDENCE/uncommitted.patch"
fi
./SC.sh build compile SCTest "$CONFIGURATION" >"$EVIDENCE/compile.log" 2>&1
run_tls_section()
{
    LABEL=$1
    SECTION=$2
    CHECKS=$3
    if ! ./SC.sh build run SCTest "$CONFIGURATION" -- --test TlsTest \
        --test-section "$SECTION" --port-offset "$PORT_OFFSET" >"$EVIDENCE/$LABEL.log" 2>&1; then
        cat "$EVIDENCE/$LABEL.log"
        return 1
    fi
    if ! grep -q "TOTAL Succeeded = $CHECKS\$" "$EVIDENCE/$LABEL.log"; then
        cat "$EVIDENCE/$LABEL.log"
        return 1
    fi
    echo "$SECTION: $CHECKS checks passed ($CONFIGURATION)."
}
run_tls_section version-bounds "Linux providers explicit protocol versions" 14
run_tls_section private-roots "Private CA verification matrix" 504
run_tls_section tickets "GnuTLS drains TLS13 tickets before application data" 1
run_tls_section key-update-core "Linux TLS13 KeyUpdate preserves fragmented application data" 4
run_tls_section key-update-async "Linux TLS13 async KeyUpdate preserves bidirectional data" 16
run_tls_section gnutls-close "GnuTLS shutdown contract" 22
run_tls_section output-failure "terminal close output failure completes once" 2
run_tls_section reentrant-close "terminal close reentrancy and pending teardown" 6
run_tls_section queued-input "terminal close retires queued decrypt" 2
run_tls_section pending-output "terminal close preserves pending writes" 4
./SC.sh build run SCTest "$CONFIGURATION" -- --test HttpsTest \
    --test-section "portable HTTPS server lifecycle" --port-offset "$PORT_OFFSET" \
    >"$EVIDENCE/portable-server.log" 2>&1
grep -q 'TOTAL Succeeded = 1$' "$EVIDENCE/portable-server.log"
./SC.sh build run SCTest "$CONFIGURATION" -- --test HttpsTest \
    --test-section "Linux TLS13 providers verify certificate policy" --port-offset "$PORT_OFFSET" \
    >"$EVIDENCE/certificate-policy.log" 2>&1
grep -q 'TOTAL Succeeded = 2$' "$EVIDENCE/certificate-policy.log"

if ! sh "$SCRIPT_DIR/CheckHttpsIndependentClients.sh" "$CONFIGURATION" 1.3 \
    >"$EVIDENCE/sc-servers.log" 2>&1; then
    cat "$EVIDENCE/sc-servers.log"
    exit 1
fi
cat "$EVIDENCE/sc-servers.log"
export SC_TLS13_PEER_CERTIFICATE="$EVIDENCE/certificate.pem"
export SC_TLS13_PEER_KEY="$EVIDENCE/key.pem"
./SC.sh build run SCTest "$CONFIGURATION" -- --test HttpsTest \
    --test-section "write independent TLS13 peer fixtures" --port-offset "$PORT_OFFSET" \
    >"$EVIDENCE/fixture.log" 2>&1
grep -q 'TOTAL Succeeded = 4$' "$EVIDENCE/fixture.log"
printf 'HTTP/1.1 200 OK\r\nContent-Length: 11\r\nConnection: close\r\n\r\nINDEPENDENT' >"$EVIDENCE/response.txt"
PORT=$((9093 + PORT_OFFSET))
(
    cd "$EVIDENCE"
    exec openssl s_server -accept "127.0.0.1:$PORT" -cert certificate.pem -key key.pem \
        -tls1_3 -HTTP -naccept 2
) >"$EVIDENCE/openssl-server.log" 2>&1 &
SERVER_PID=$!
ATTEMPTS=0
while ! grep -q '^ACCEPT' "$EVIDENCE/openssl-server.log"; do
    if ! kill -0 "$SERVER_PID" 2>/dev/null; then
        cat "$EVIDENCE/openssl-server.log"
        exit 1
    fi
    ATTEMPTS=$((ATTEMPTS + 1))
    if [ "$ATTEMPTS" -ge 200 ]; then
        cat "$EVIDENCE/openssl-server.log"
        echo "OpenSSL did not publish its ACCEPT readiness marker." >&2
        exit 1
    fi
    sleep 0.05
done
if ! ./SC.sh build run SCTest "$CONFIGURATION" -- --test HttpsTest \
    --test-section "Linux TLS13 clients verify independent OpenSSL server" --port-offset "$PORT_OFFSET" \
    >"$EVIDENCE/sc-clients.log" 2>&1; then
    cat "$EVIDENCE/sc-clients.log" "$EVIDENCE/openssl-server.log"
    exit 1
fi
grep -q 'TOTAL Succeeded = 2$' "$EVIDENCE/sc-clients.log"
ATTEMPTS=0
while kill -0 "$SERVER_PID" 2>/dev/null; do
    ATTEMPTS=$((ATTEMPTS + 1))
    if [ "$ATTEMPTS" -ge 200 ]; then
        echo "OpenSSL did not finish its two accepted connections." >&2
        exit 1
    fi
    sleep 0.05
done
wait "$SERVER_PID"
SERVER_PID=
cat "$EVIDENCE/sc-clients.log"
echo "Authenticated TLS 1.3 client/server independent-peer matrix passed ($CONFIGURATION)."

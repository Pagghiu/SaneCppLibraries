#!/bin/sh
set -eu

SCRIPT_DIR=$(cd -- "$(dirname -- "$0")" 2>/dev/null && pwd)
REPO_ROOT=$(cd -- "$SCRIPT_DIR/../.." 2>/dev/null && pwd)
CONFIGURATION=${1:-Debug}
TLS_VERSION=${2:-1.2}
case "$TLS_VERSION" in
    1.2) ;;
    1.3)
        if [ "$(uname -s)" != Linux ]; then
            echo "The explicit TLS 1.3 peer matrix currently requires Linux." >&2
            exit 1
        fi
        ;;
    *) echo "Expected TLS version 1.2 or 1.3." >&2; exit 1 ;;
esac
PORT_OFFSET=${SC_HTTPS_INTEROP_PORT_OFFSET:-700}
TMP_DIR=$(mktemp -d)
SERVER_PID=

cleanup()
{
    if [ -n "$SERVER_PID" ]; then
        kill "$SERVER_PID" 2>/dev/null || true
        wait "$SERVER_PID" 2>/dev/null || true
    fi
    rm -rf "$TMP_DIR"
}
trap cleanup EXIT HUP INT TERM

# The server writes its public test certificate only after the listener is ready.
CA_FILE="$TMP_DIR/ca.pem"
export SC_HTTPS_INDEPENDENT_CA_PATH="$CA_FILE"
LOG_FILE="$TMP_DIR/server.log"
BODY_FILE="$TMP_DIR/body"

start_server()
{
    SECTION=$1
    OFFSET=$((PORT_OFFSET + ${3:-0}))
    PORT=$(($2 + OFFSET))
    rm -f "$CA_FILE"
    ./SC.sh build run SCTest "$CONFIGURATION" -- --test HttpsTest \
        --test-section "$SECTION" --port-offset "$OFFSET" >"$LOG_FILE" 2>&1 &
    SERVER_PID=$!
    ATTEMPTS=0
    while [ ! -s "$CA_FILE" ]; do
        if ! kill -0 "$SERVER_PID" 2>/dev/null || [ "$ATTEMPTS" -ge 200 ]; then
            cat "$LOG_FILE"
            return 1
        fi
        ATTEMPTS=$((ATTEMPTS + 1))
        sleep 0.05
    done
}

finish_server()
{
    STATUS=0
    wait "$SERVER_PID" || STATUS=$?
    SERVER_PID=
    if [ "$STATUS" -ne 0 ]; then
        cat "$LOG_FILE"
        return 1
    fi
    echo "$SECTION passed ($CONFIGURATION)."
}

verified_request()
{
    curl -4 -H "Connection: close" --fail --silent --show-error --http1.1 "--tlsv$TLS_VERSION" --tls-max "$TLS_VERSION" \
        --retry 20 --retry-connrefused --retry-delay 0 --retry-max-time 5 --max-time 10 \
        --noproxy '*' --cacert "$CA_FILE" "https://localhost:$PORT/" >"$BODY_FILE"
    if [ "$(tr -d '\r\n' <"$BODY_FILE")" != INDEPENDENT ]; then
        cat "$LOG_FILE"
        echo "Unexpected HTTPS body for $SECTION" >&2
        return 1
    fi
}

reject_tls11()
{
    if openssl s_client -connect "127.0.0.1:$PORT" -servername localhost -tls1_1 \
        -cipher 'ALL:@SECLEVEL=0' -CAfile "$CA_FILE" -verify_return_error \
        </dev/null >"$TMP_DIR/tls11.log" 2>&1; then
        echo "Server accepted TLS 1.1" >&2
        return 1
    fi
}

run_native()
{
    start_server "native HTTPS server reuses one slot for independent clients" 9075
    for request in 1 2 3; do verified_request; done
    for mode in orderly abrupt; do
        "$SCRIPT_DIR/CheckHttpsOpenSslPeer.sh" "$mode" "$PORT" "$CA_FILE"
        sleep 0.1
        verified_request
    done
    finish_server

    start_server "native HTTPS server rejects independent protocol violations" 9070 40
    if curl --fail --silent --show-error --http1.1 --max-time 2 --noproxy '*' \
        "http://localhost:$PORT/" >/dev/null 2>&1; then
        echo "Native HTTPS server accepted plaintext HTTP" >&2
        return 1
    fi
    sleep 0.1
    reject_tls11
    finish_server
}

run_linux()
{
    BACKEND=$1
    if [ "$TLS_VERSION" = 1.3 ]; then
        start_server "$BACKEND TLS13 server accepts independent curl client" "$4"
        STATUS=0
        curl --fail --silent --show-error --http1.1 --tlsv1.2 --tls-max 1.2 \
            --max-time 5 --noproxy '*' --cacert "$CA_FILE" "https://localhost:$PORT/" \
            >"$TMP_DIR/rejected.body" 2>"$TMP_DIR/rejected.log" || STATUS=$?
        if [ "$STATUS" -ne 35 ]; then
            cat "$LOG_FILE" "$TMP_DIR/rejected.log"
            echo "Expected TLS negotiation rejection, curl returned $STATUS." >&2
            return 1
        fi
        verified_request
        finish_server
        return
    fi

    start_server "$BACKEND server accepts independent curl client" "$2"
    verified_request
    finish_server

    # No ALPN extension. Verify both the authenticated response and fallback to HTTP/1.1.
    start_server "$BACKEND server accepts independent curl client" "$2" 20
    printf 'GET / HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n' | \
        openssl s_client -quiet -connect "127.0.0.1:$PORT" -servername localhost \
        -CAfile "$CA_FILE" -verify_hostname localhost -verify_return_error >"$BODY_FILE"
    grep -q '^HTTP/1.1 200' "$BODY_FILE"
    grep -q INDEPENDENT "$BODY_FILE"
    finish_server

    start_server "$BACKEND server rejects independent policy violations" "$3"
    if openssl s_client -connect "127.0.0.1:$PORT" -servername localhost -alpn h2 \
        -CAfile "$CA_FILE" -verify_return_error </dev/null >"$TMP_DIR/alpn.log" 2>&1; then
        echo "$BACKEND accepted an ALPN mismatch" >&2
        return 1
    fi
    sleep 0.1
    reject_tls11
    finish_server
}

cd "$REPO_ROOT"
./SC.sh build compile SCTest "$CONFIGURATION"
case "$(uname -s)" in
    Darwin) run_native ;;
    Linux)
        run_linux GnuTLS 9062 9065 9068
        run_linux OpenSSL3 9063 9066 9069
        ;;
    *) echo "Unsupported independent client platform: $(uname -s)" >&2; exit 1 ;;
esac

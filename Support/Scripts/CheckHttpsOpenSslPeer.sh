#!/bin/sh
set -eu

MODE=${1:?usage: CheckHttpsOpenSslPeer.sh orderly|abrupt port ca-file}
PORT=${2:?usage: CheckHttpsOpenSslPeer.sh orderly|abrupt port ca-file}
CA_FILE=${3:?usage: CheckHttpsOpenSslPeer.sh orderly|abrupt port ca-file}

case "$MODE" in
    orderly | abrupt) ;;
    *)
        echo "Unknown OpenSSL peer mode: $MODE" >&2
        exit 1
        ;;
esac

# Prefer Git's MSYS build so a killed background job closes the actual peer socket.
case "$(uname -s)" in
    MINGW* | MSYS*)
        if [ -x /usr/bin/openssl.exe ]; then
            PATH="/usr/bin:$PATH"
            CA_FILE=$(cygpath -u "$CA_FILE")
        fi
        ;;
esac
TMP_DIR=$(mktemp -d)
CLIENT_PID=

cleanup()
{
    if [ -n "$CLIENT_PID" ]; then
        kill "$CLIENT_PID" 2>/dev/null || true
        wait "$CLIENT_PID" 2>/dev/null || true
    fi
    rm -rf "$TMP_DIR"
}
trap cleanup EXIT HUP INT TERM

wait_for_peer()
{
    ATTEMPTS=0
    while kill -0 "$CLIENT_PID" 2>/dev/null; do
        ATTEMPTS=$((ATTEMPTS + 1))
        if [ "$ATTEMPTS" -ge 200 ]; then
            cat "$TMP_DIR/error" >&2
            echo "Independent OpenSSL client timed out" >&2
            return 1
        fi
        sleep 0.05
    done
    if ! wait "$CLIENT_PID"; then
        CLIENT_PID=
        cat "$TMP_DIR/error" >&2
        return 1
    fi
    CLIENT_PID=
}

# Require a clean TLS shutdown on the orderly path. Keep the second connection
# alive until the verified response arrives, then sever it without close_notify.
CONNECTION=keep-alive
if [ "$MODE" = orderly ]; then CONNECTION=close; fi
printf 'GET / HTTP/1.1\r\nHost: localhost\r\nConnection: %s\r\n\r\n' "$CONNECTION" >"$TMP_DIR/request"
openssl s_client -quiet -ign_eof -tls1_2 -connect "127.0.0.1:$PORT" -servername localhost \
    -CAfile "$CA_FILE" -no-CApath -no-CAstore -verify_hostname localhost -verify_return_error <"$TMP_DIR/request" \
    >"$TMP_DIR/response" 2>"$TMP_DIR/error" &
CLIENT_PID=$!

if [ "$MODE" = orderly ]; then
    wait_for_peer
else
    ATTEMPTS=0
    while ! grep -q 'INDEPENDENT' "$TMP_DIR/response" 2>/dev/null; do
        if ! kill -0 "$CLIENT_PID" 2>/dev/null; then
            cat "$TMP_DIR/error" >&2
            exit 1
        fi
        ATTEMPTS=$((ATTEMPTS + 1))
        if [ "$ATTEMPTS" -ge 200 ]; then
            cat "$TMP_DIR/error" >&2
            exit 1
        fi
        sleep 0.05
    done

    kill -9 "$CLIENT_PID"
    wait "$CLIENT_PID" 2>/dev/null || true
    CLIENT_PID=
fi

if ! grep -q 'INDEPENDENT' "$TMP_DIR/response"; then
    cat "$TMP_DIR/error" >&2
    echo "Independent OpenSSL client returned an unexpected HTTPS response" >&2
    exit 1
fi

#!/bin/sh
set -eu
configuration=${1:?Debug or Release}
backend=${2:?gnutls or openssl}
certificate=${3:?PEM certificate chain}
key=${4:?PEM private key}
ca=${5:?PEM trusted root bundle}
case "$configuration" in Debug|Release) ;; *) exit 2 ;; esac
case "$backend" in gnutls) provider=GnuTLS ;; openssl) provider=OpenSSL3 ;; *) exit 2 ;; esac
test "$(uname -s)" = Linux
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
certificate=$(readlink -f -- "$certificate")
key=$(readlink -f -- "$key")
ca=$(readlink -f -- "$ca")
test -r "$certificate" && test -r "$key" && test -r "$ca"
command -v curl >/dev/null
command -v timeout >/dev/null
cd "$root"
mkdir -p _Build/Validation
evidence=$(mktemp -d "$root/_Build/Validation/BasicHttpsTls13-$configuration-$backend.XXXXXX")
port=${SC_HTTPS_BASIC_TLS13_PORT:-17453}
case "$port" in ''|*[!0-9]*) exit 2 ;; esac
test "$port" -gt 0 && test "$port" -le 65535
echo "Evidence: $evidence"
./SC.sh build configure BasicHttpsServer >"$evidence/configure.log" 2>&1
./SC.sh build compile BasicHttpsServer "$configuration" >"$evidence/compile.log" 2>&1
timeout --kill-after=5s 30s ./SC.sh build run BasicHttpsServer "$configuration" -- \
    "--backend=$backend" --tls-version=1.3 "--certificate=$certificate" "--private-key=$key" \
    "--port=$port" --seconds=12 >"$evidence/server.log" 2>&1 &
server=$!
finish() {
    # The example has its own lifetime, with an outer process-group watchdog for a stuck runner.
    # Linux PEM fixtures have no persisted native key to delete. Never modify the caller's identity files.
    if test -n "$server"; then wait "$server" || :; fi
}
trap finish EXIT
trap 'exit 129' HUP
trap 'exit 130' INT
trap 'exit 143' TERM
attempt=0
until grep -q '^Listening:' "$evidence/server.log"; do
    if ! kill -0 "$server" 2>/dev/null; then echo 'Server exited before readiness' >&2; exit 1; fi
    attempt=$((attempt + 1))
    if test "$attempt" -ge 300; then echo 'Readiness deadline exceeded' >&2; exit 1; fi
    sleep 0.05
done
printf 'Hello over HTTPS\n' >"$evidence/expected-body.txt"
for request in first second; do
    curl --noproxy '*' --fail --silent --show-error --max-time 3 --http1.1 \
        --tlsv1.3 --tls-max 1.3 --cacert "$ca" "https://localhost:$port/" \
        >"$evidence/$request.body" 2>"$evidence/$request.err"
    cmp -s "$evidence/expected-body.txt" "$evidence/$request.body"
    if test "$request" = first; then
        rejected=0
        curl --noproxy '*' --fail --silent --show-error --max-time 3 --http1.1 \
            --tlsv1.2 --tls-max 1.2 --cacert "$ca" "https://localhost:$port/" \
            >"$evidence/rejected.body" 2>"$evidence/rejected.err" || rejected=$?
        printf '%s\n' "$rejected" >"$evidence/rejected.exit"
        if test "$rejected" -ne 35; then
            echo 'Expected TLS negotiation failure (curl 35), not success, timeout, connect or local-option failure' >&2
            exit 1
        fi
    fi
done
if wait "$server"; then server=''; else server=''; echo 'Server failed or exceeded its deadline' >&2; exit 1; fi
test "$(grep -Ec "^TLS: $provider / TLSv?1\.3 / .+" "$evidence/server.log")" -eq 2
grep -q '^Stopped: 2 requests, 1 peer errors' "$evidence/server.log"
grep -Eq '^Peer TLS error: (GnuTLS|OpenSSL) handshake failed' "$evidence/server.log"
grep -q 'Tool "build" executed successfully' "$evidence/server.log"
echo "PASS BasicHttpsServer $configuration $backend: verified TLS 1.3, rejected TLS 1.2, healthy after rejection, natural teardown"

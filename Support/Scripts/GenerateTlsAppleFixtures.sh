#!/bin/sh
set -eu

SCRIPT_DIR=$(cd -- "$(dirname -- "$0")" 2>/dev/null && pwd)
REPO_ROOT=$(cd -- "$SCRIPT_DIR/../.." 2>/dev/null && pwd)
OPENSSL=${SC_TLS_OPENSSL_EXECUTABLE:-openssl}
TEMP=$(mktemp -d)
trap 'rm -rf "$TEMP"' EXIT HUP INT TERM

# Print replacement constants; never overwrite tracked source or existing keys.
generate()
{
    SOURCE=$1
    KEY_NAME=$2
    CERTIFICATE_NAME=$3
    HOST=$4
    shift 4
    awk -v name="$KEY_NAME" '
        $0 ~ ("static constexpr const char " name "\\[\\]") {
            printing = 1
            sub(/^.*R"\(/, "")
        }
        printing {
            print
            if ($0 ~ /-----END PRIVATE KEY-----/) exit
        }
    ' "$REPO_ROOT/$SOURCE" > "$TEMP/key.pem"
    "$OPENSSL" req -new -x509 -key "$TEMP/key.pem" -out "$TEMP/certificate.pem" \
        -days 365 -subj "/CN=$HOST" -addext "subjectAltName=DNS:$HOST" \
        -addext extendedKeyUsage=serverAuth \
        -addext keyUsage=critical,digitalSignature,keyEncipherment \
        -addext basicConstraints=critical,CA:FALSE "$@"
    "$OPENSSL" x509 -in "$TEMP/certificate.pem" -noout -dates >&2
    printf 'static constexpr const char %s[] = R"(' "$CERTIFICATE_NAME"
    cat "$TEMP/certificate.pem"
    printf ')";\n\n'
}

generate Tests/Libraries/Tls/TlsTest.cpp ApiLocalhostPrivateKey AppleApiLocalhostCertificate api.localhost
generate Tests/Libraries/Https/HttpsTestCertificate.h HttpsTestPrivateKey HttpsTestAppleCertificate localhost
generate Tests/Libraries/Https/HttpsTestCertificate.h HttpsTestPrivateKey HttpsTestAppleWrongHostCertificate wrong.localhost
# Requires an OpenSSL req supporting explicit validity dates. Replace before 2050-01-01.
generate Tests/Libraries/Https/HttpsTestCertificate.h HttpsTestPrivateKey HttpsTestAppleFutureCertificate localhost \
    -not_before 20500101000000Z -not_after 20510101000000Z

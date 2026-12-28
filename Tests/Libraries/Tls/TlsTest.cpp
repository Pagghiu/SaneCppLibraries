// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#include "Libraries/Tls/Tls.h"
#include "Libraries/Common/Deferred.h"
#include "Libraries/File/File.h"
#include "Libraries/Http/HttpAsyncClient.h"
#include "Libraries/Http/HttpAsyncServer.h"
#include "Libraries/Http/HttpParser.h"
#include "Libraries/Memory/String.h"
#include "Libraries/Socket/Socket.h"
#include "Libraries/Strings/StringBuilder.h"
#include "Libraries/Testing/Testing.h"
#include "Libraries/Threading/Threading.h"
#include "Libraries/Tls/Internal/TlsClientHello.h"
#include "Libraries/Tls/Internal/TlsTestHooks.h"
#include "Libraries/Tls/TlsAsyncStreams.h"
#include "Libraries/Tls/TlsErrorFormatter.h"
#include "TlsTestEncryptedKey.h"
#include "TlsTestPrivateTrust.h"

#if SC_PLATFORM_WINDOWS || SC_PLATFORM_APPLE
#include "TlsTestNativeAvailability.h"
#include "TlsTestPkcs12.h"
#endif

#if SC_PLATFORM_WINDOWS
#include "TlsTestBorrowedIdentity.h"
#if SC_TLS_ENABLE_TEST_HOOKS
#include "TlsTestProvisionJournal.h"
#endif
#include "TlsTestSchannelKeys.h"
#include <schannel.h>
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "TlsTestSchannelRecords.h"
#include "TlsTestSchannelStep.h"
#include "TlsTestSchannelVectors.h"

namespace SC
{
struct TlsTest;
} // namespace SC

#if SC_PLATFORM_WINDOWS
static_assert(sizeof(SC::TlsConnection) <= 82 * 1024, "TlsConnection Windows storage unexpectedly large");
#elif SC_PLATFORM_APPLE || SC_PLATFORM_LINUX
static_assert(sizeof(SC::TlsConnection) <= 34 * 1024, "TlsConnection buffered storage unexpectedly large");
#endif

static constexpr const char TestCertificate[] = R"(-----BEGIN CERTIFICATE-----
MIIDCTCCAfGgAwIBAgIUcfNV3zKE08w8qTye8oeR0rBtStwwDQYJKoZIhvcNAQEL
BQAwFDESMBAGA1UEAwwJbG9jYWxob3N0MB4XDTI2MDUyMjE1MzI1OVoXDTM2MDUx
OTE1MzI1OVowFDESMBAGA1UEAwwJbG9jYWxob3N0MIIBIjANBgkqhkiG9w0BAQEF
AAOCAQ8AMIIBCgKCAQEApA3pHGHXlBShzzuZRkJI1YlcL8f3giOKpOBrRJwMxELm
6f98nDkCgiTefXqe0F/KfVyuN1o8G9Bea66uDfPDQLhE6Bj1uORaP7M1RjDOm4rV
YlIxXezlVvgAB/kRDZZ27x3YAHEja3A3XamqS2WeCkUVPKNmbSR/wberAAZjRYSr
8WDnO9VX5nVu/332vMlY4YTZpUYfORXQNFuWDrto049SPcsvcV4KHsR/JkHyOlPl
zQ0f6HXoz1PL2eYkKq0PFwlDDouxTEsvJgJgDRU8EHcfl8pqxjMnCwBaKJT0mjMv
sNxoJOJfW+EcQK/PqLIaXSOAcip7vrynbTyA7SGwiQIDAQABo1MwUTAdBgNVHQ4E
FgQUaPp4GQoX4iwrdYkQCmzf7MTIQJMwHwYDVR0jBBgwFoAUaPp4GQoX4iwrdYkQ
Cmzf7MTIQJMwDwYDVR0TAQH/BAUwAwEB/zANBgkqhkiG9w0BAQsFAAOCAQEAg0Oj
seyrntY2eAcKfNOWw2z8i7I5i9khJEa2DL2yzf5LAeA5fV3G3H3F2Wi1Pa39b5Ma
tkSEIoArygHdMQO+0pVifbBHG6H6Pe9ze7lDJKQSnyy4P9lQsag4Ry4RBhlVuTnj
W1qPsiryWItnLk3/veiPOEYhc9WZvOpzNE5LXltudM+vTx7xKmZwbFfMqXC81XUA
wcH3vdgXFiDPMe9orxWenB17IBzdj79dnj5Ffl3bFFSiB1mjODq2p2KZnHDaTyIk
fdTKJnrCff8krkMqrogmvu12FRT+BFKXKbxtBZ24sDSkMtY37q9S9GIkt2oTILAE
Giqfu4ZhMtGNF0ohEw==
-----END CERTIFICATE-----
)";

static constexpr const char TestPrivateKey[] = R"(-----BEGIN PRIVATE KEY-----
MIIEvQIBADANBgkqhkiG9w0BAQEFAASCBKcwggSjAgEAAoIBAQCkDekcYdeUFKHP
O5lGQkjViVwvx/eCI4qk4GtEnAzEQubp/3ycOQKCJN59ep7QX8p9XK43Wjwb0F5r
rq4N88NAuEToGPW45Fo/szVGMM6bitViUjFd7OVW+AAH+RENlnbvHdgAcSNrcDdd
qapLZZ4KRRU8o2ZtJH/Bt6sABmNFhKvxYOc71VfmdW7/ffa8yVjhhNmlRh85FdA0
W5YOu2jTj1I9yy9xXgoexH8mQfI6U+XNDR/odejPU8vZ5iQqrQ8XCUMOi7FMSy8m
AmANFTwQdx+XymrGMycLAFoolPSaMy+w3Ggk4l9b4RxAr8+oshpdI4ByKnu+vKdt
PIDtIbCJAgMBAAECggEAGvbHrsjiGaOpKMTfShimR0/+spfHtZXJOZTtQedILeXf
yuwZe2/fWqwGqacYJ/WRSY43JZU+NfAcj3m0Kp+QeGMREvjZ7Qa9/U743aLeAoYM
0SPjRfskLWmGT8kp0Arqsh3nR8NQvV2XVrIGnG0vpE57JsP7QiByoyYLWW4IrlR/
BrEMS9DbLeZU4kc8yYahCrjbEcyQDkZdpu9eJlfYaseggoaX3pZgRk6gUPsFZb0g
IEo61ldSwGtUiKlm4aIFE072Ep/BAbFtod6O5JWD7n36kWEdLhxWbgceWOdrRraH
9zL+OF+0+NKPtKJRY3h48I9yciNkQMpf+PyrbWFdpQKBgQDQzgzKqvK76fQ04TEG
vCF6UzZfT3xi/pvq96pg2pP6Efm6/TI6Th64XP2cSP5OmaX2lm+V635BxqgZii4D
Q7rhd2xOM4eEDN2axKJNYcy+t00lrSSb/6VUIZhfrdBIyuJ2+Zg0cmuqIQ7RJlMY
TqIsj3w8LljxdU9xFvlJ02gA0wKBgQDJInywPleR8nCKXKDKXuTjGENUIKPZA1Ir
FA9Jpj8+du0bPMjYPeYrEsYidrSnUzScp/J94K6V44nKmbpv0AGV5rBG8gamNtqg
WfSr/xCMRfB6EAP2pEt42Ha6bfS6z5zuWrbnHTr/17RP0+k+jdHv8w1NVmpUrJho
ohe6tzhPswKBgQCKu90T63FMGa4AVH9WkjlMJW3C9fUXcUP3Yob5w0D+rmLXMtPk
mXMf2+lFpdoSL1Rt+pY5bjZ9TZjzHzRjRuUsWUTE0MgBnOrAolWURJ7dOL0xg1EH
tVwMAiZTrBDvzJ2bn0rZzgxrBXvqyyP6yoRGRy+sbL77743Q/gq0WpqHsQKBgB+f
jHspUhtgQtF+PsmSoeoSpoNTnm9AVmrvfHfX65mmmSDvLaTSFp4vFXfVshGcw2jd
/wJLkSd/3uo7wVRTH+yxmIWPB/yaI0WS3yUrtS5Y0LZgTj85FaSqZABryU6V1daj
7J3pupz/DRp/9uwe4CMZ072VGKK3gD7zPUfeBryBAoGAAXrO3YJYMyuldT7JnV6j
FfzSht/3nTjeF7ebkvQFTJcIESrHuAxrxeSm45iv/G1/h/GHwZ1dqbaPxSy6MF5y
/PK6mS0ziFVAgpyoeNfMNXQ6nEUCvpyavA9WiNpygi5QPLXHWJDPpjPrfTbagstT
3J/eDm5F7zvS32xcWOw7/Ac=
-----END PRIVATE KEY-----
)";

static constexpr const char ApiLocalhostCertificate[] = R"(-----BEGIN CERTIFICATE-----
MIIDKzCCAhOgAwIBAgIUYbtRmtpD3nizW/6YF0MSfnQQOtUwDQYJKoZIhvcNAQEL
BQAwGDEWMBQGA1UEAwwNYXBpLmxvY2FsaG9zdDAeFw0yNjA2MDUyMTI0MzJaFw0z
NjA2MDIyMTI0MzJaMBgxFjAUBgNVBAMMDWFwaS5sb2NhbGhvc3QwggEiMA0GCSqG
SIb3DQEBAQUAA4IBDwAwggEKAoIBAQCnpLMEBM8WDKXWfw8KRAytavgs8aydedlP
WJ7LD5HnzZ9HRF+Q4mV44gGgb7ajhHDa8jxLkEQkTkpjBVjLLt17wJN0GxCyKYJc
OmTBwVtxL8YiYBoAaGi2PU/Oiau4LRXZJ+vTP5cThOr3Hxlv30QcwO/UZ8he2Qg6
UWSjTdG8sKhv1S6mhTzkO6Bw1lTvauHpinSaltWrONyNYfAixQNhaEAMB/uC5upb
OdE5AzvBz51t8pZpiJlAUT2z3DUu8i8/ZDlYgy4J9RtzspPm2cSQocpE+lMPWxk1
7rNUSjvIL8pw2HCE4Zu5VNCTbWzyQEAKlr+N/Le3FgkKgu3TYTPxAgMBAAGjbTBr
MB0GA1UdDgQWBBTZmPel4AXpzHA6FsDq7kMVmnj/PzAfBgNVHSMEGDAWgBTZmPel
4AXpzHA6FsDq7kMVmnj/PzAPBgNVHRMBAf8EBTADAQH/MBgGA1UdEQQRMA+CDWFw
aS5sb2NhbGhvc3QwDQYJKoZIhvcNAQELBQADggEBAH0G7t6xGTD5K/3SMqdcATeO
sQEM7KWhibo+RIpvOYulGJyugd8BWfyI1VGa6C4dBVcO6PtWiTycyHwLRPKAIB5j
yjihoigR3yqXp4X0TPY1HiDNesnH7/W7m4NzjDyPpZ+lPy8K88ra504Fswzxel+s
wEKez1WoGtyBhLGMQ8VSVgfUMH7wTJ1r4qPbciCwaeA6aEV1QoNRysOSjSjirW5L
k4kRVEm5zlCj+lvZkFyddDYTUCN9aB41WARZ0scgEfjB/VRtAymHPb6enRborojq
hlXuBZ4p8ui7DgJtGa1vIFq46qBXgtfNZ8XFdj+Fr86SwRCW2UVUhWge7aVem+0=
-----END CERTIFICATE-----
)";

static constexpr const char ApiLocalhostPrivateKey[] = R"(-----BEGIN PRIVATE KEY-----
MIIEvQIBADANBgkqhkiG9w0BAQEFAASCBKcwggSjAgEAAoIBAQCnpLMEBM8WDKXW
fw8KRAytavgs8aydedlPWJ7LD5HnzZ9HRF+Q4mV44gGgb7ajhHDa8jxLkEQkTkpj
BVjLLt17wJN0GxCyKYJcOmTBwVtxL8YiYBoAaGi2PU/Oiau4LRXZJ+vTP5cThOr3
Hxlv30QcwO/UZ8he2Qg6UWSjTdG8sKhv1S6mhTzkO6Bw1lTvauHpinSaltWrONyN
YfAixQNhaEAMB/uC5upbOdE5AzvBz51t8pZpiJlAUT2z3DUu8i8/ZDlYgy4J9Rtz
spPm2cSQocpE+lMPWxk17rNUSjvIL8pw2HCE4Zu5VNCTbWzyQEAKlr+N/Le3FgkK
gu3TYTPxAgMBAAECggEACqwFaWAU/sZXWExGXNTwKaoBmnrYDj5PgymVEkAvfZ4t
YZAMtWB0LTnV+Kyj58zqkkWRaQ4KCHWjbqJMgMK+/r3HpUCD05Oo5M4i0+LHO3Fb
H50Wiqga4l8M0Y0aDWNxXJ2Z+Zy2tVtkyc6FBAYmg94UZmUk8ETIrU25Jlwx2d0a
hYD2rx/2bACCE8lIk/hgBO9Qy4ngTgxgkRBJaF7djzLmxWOwJ2cNzjaWDGKE2317
sozlkuzliJllF5Eavr/P8mxkdMbsA8wuhKsUA9HAHMfCvO7BeTmDq2jodl35Nwf9
GJy8cmDcKrNjTlHJB3+EGsusYfVqLK/znqTc9FvDQQKBgQDrHVCwWYLD03yhEvJB
A5lXj62LRrfAqNUGEHDNbcgJ2GLd48OZnEgLiBmw+OGzMPxT+BaCQc26jcZcsKJk
9G5zkHeynAj1rrvHQ//HHJ1K6LbHa1TAoSc/wc4K9Sgpy83qril1QkwAo3c///8/
1fUgwKAKh5Wlw38AnpoNieyJvQKBgQC2iQnCSKy3qAGhlqDNpZABzYI8W86llOEZ
ptxd0bBG+C4BreJa1rcYbT3PEjKjcQTqt1t1HgGHt8M6S742V8+n6RLidhKX6dDf
TUynDxkinOF34qL4SqzMojxmovjcasJTkvRgrv3DnGWp/1wNnV1PQSQqP3swQgCO
RpKA+p+kRQKBgCz+mTiGiM3tJUa2F4J1q9zj9DRZPkUyikH014GY5tVrgdAxDHfT
Pr5mN3R0zMy8LS3spnIbIcH36+RFMW7ckF6xYRbfYZ+S5wDFdKeoRDnXu1MCqV+L
97Tt4/6Y2CzXgfrNhcWZAG6G2gV3emO/EIBKHNanB+6HMUDvGVBJ+uiJAoGBAKze
3eotD74jk9/oGsSIHvlGGyh0viGc/Q5hM+R6eVrNIi0e8/eZz++HTfk1P9YAbGqq
Wihx0XsqMu+b2jn3McfQ+byVnAhZPSKuP4Eb0G8yamoyrqs9daebol6Fy/Bb/0xN
KboDIHvIO5QjLpgKR9uOUuTcGBvc9k/IUGlschKNAoGAVic0WC4/TTosQS6ALXxM
hW63EjNZSKehK7X3aIHdsor1qs0dErdFRU9rEWOi9uUJyMdZVXX/ai4BVXTnelrC
mQRUw9IuuXFKsVdlqOR9JJ3iT73Z2ys6NPhIBlm1SDiLP0hWiUMnGSFn5x41hv69
XwMFWXIFHriunrcIXj1vjzA=
-----END PRIVATE KEY-----
)";

static constexpr SC::TlsCertificateChain LocalhostIdentity    = {{TestCertificate, sizeof(TestCertificate) - 1},
                                                                 {TestPrivateKey, sizeof(TestPrivateKey) - 1}};
static constexpr SC::TlsCertificateChain ApiLocalhostIdentity = {
    {ApiLocalhostCertificate, sizeof(ApiLocalhostCertificate) - 1},
    {ApiLocalhostPrivateKey, sizeof(ApiLocalhostPrivateKey) - 1}};

static SC::TlsClientOptions localhostClient(SC::TlsVersion minimum, SC::TlsVersion maximum,
                                            SC::TlsVerifyMode verifyMode = SC::TlsVerifyMode::Default)
{
    SC::TlsClientOptions options;
    options.serverName     = "localhost";
    options.minimumVersion = minimum;
    options.maximumVersion = maximum;
    options.verifyMode     = verifyMode;
    options.caCertificates = LocalhostIdentity.pemCertificateChain;
    return options;
}

static SC::TlsServerOptions localhostServer(SC::TlsVersion minimum, SC::TlsVersion maximum)
{
    SC::TlsServerOptions options;
    options.minimumVersion = minimum;
    options.maximumVersion = maximum;
    options.certificate    = LocalhostIdentity;
    return options;
}

static SC::Result transferEncrypted(SC::TlsConnection& source, SC::TlsConnection& destination, SC::Span<char> storage)
{
    SC::size_t produced = 0;
    SC_TRY(source.produceEncrypted(storage, produced));
    if (produced == 0)
    {
        return SC::Result(true);
    }
    SC::size_t consumed = 0;
    SC_TRY(destination.consumeEncrypted({storage.data(), produced}, consumed));
    SC_TRY(SC::Result::Explicit(consumed == produced));
    return SC::Result(true);
}

static bool resultEquals(SC::Result result, SC::Result expected)
{
    return not result and result.isError(expected.category(), expected.errorValue());
}

#if SC_PLATFORM_WINDOWS || SC_PLATFORM_APPLE
static int base64Value(char character)
{
    if (character >= 'A' and character <= 'Z')
    {
        return character - 'A';
    }
    if (character >= 'a' and character <= 'z')
    {
        return character - 'a' + 26;
    }
    if (character >= '0' and character <= '9')
    {
        return character - '0' + 52;
    }
    if (character == '+')
    {
        return 62;
    }
    if (character == '/')
    {
        return 63;
    }
    return -1;
}

static SC::Result decodeBase64(SC::Span<const char> encoded, SC::Span<char> output, SC::size_t& outputSize)
{
    SC::uint32_t accumulator = 0;
    int          bits        = -8;
    outputSize               = 0;
    for (char character : encoded)
    {
        if (character == '=')
        {
            break;
        }
        const int value = base64Value(character);
        if (value < 0)
        {
            SC_TRY(
                SC::Result::Explicit(character == ' ' or character == '\n' or character == '\r' or character == '\t'));
            continue;
        }
        accumulator = (accumulator << 6u) | static_cast<SC::uint32_t>(value);
        bits += 6;
        if (bits >= 0)
        {
            SC_TRY(SC::Result::Explicit(outputSize < output.sizeInBytes()));
            output[outputSize++] = static_cast<char>((accumulator >> bits) & 0xffu);
            bits -= 8;
        }
    }
    return SC::Result(true);
}
#endif

static SC::Result expectClientStartMessage(SC::TlsBackend& backend, const SC::TlsClientOptions& options,
                                           SC::Result expected, bool expectErrorState = false)
{
    SC::TlsConnection connection;
    SC_TRY(connection.init(backend));

    const SC::Result result = connection.startClient(options);
    SC_TRY(SC::Result::Explicit(resultEquals(result, expected)));
    if (expectErrorState)
    {
        SC_TRY(SC::Result::Explicit(connection.getState() == SC::TlsConnectionState::Error));
    }
    return connection.close();
}

#if SC_PLATFORM_APPLE || SC_PLATFORM_LINUX
static SC::Result expectServerStartError(SC::TlsBackend& backend, const SC::TlsServerOptions& options,
                                         SC::Result expected)
{
    SC::TlsConnection connection;
    SC_TRY(connection.init(backend));

    const SC::Result result = connection.startServer(options);
    SC_TRY(SC::Result::Explicit(resultEquals(result, expected)));
    SC_TRY(SC::Result::Explicit(connection.getState() == SC::TlsConnectionState::Idle));
    return connection.close();
}

#endif

static SC::Result writeTestCertificateFile(SC::StringSpan path, SC::Span<const char> certificate)
{
    SC::FileDescriptor file;
    SC_TRY(file.open(path, SC::FileOpen::Write));
    SC_TRY(file.write(certificate, 0));
    return file.close();
}

static SC::Result completeMemoryBIOHandshake(SC::TlsConnection& client, SC::TlsConnection& server,
                                             SC::Span<char> encryptedStorage)
{
    for (int idx = 0; idx < 32; ++idx)
    {
        SC_TRY(transferEncrypted(client, server, encryptedStorage));
        if (client.getState() == SC::TlsConnectionState::Connected and
            server.getState() == SC::TlsConnectionState::Connected)
        {
            return SC::Result(true);
        }
        SC_TRY(transferEncrypted(server, client, encryptedStorage));
        if (client.getState() == SC::TlsConnectionState::Connected and
            server.getState() == SC::TlsConnectionState::Connected)
        {
            return SC::Result(true);
        }
    }
    return SC::Result(false);
}

static bool bytesEqual(SC::Span<const char> left, SC::Span<const char> right);

#if SC_PLATFORM_LINUX
static SC::Result expectLinuxKeyUpdate(bool gnuTLSServer, bool serverInitiates)
{
    using namespace SC;
    TlsBackendOptions clientBackendOptions;
    clientBackendOptions.backend        = gnuTLSServer ? TlsBackendKind::OpenSSL3 : TlsBackendKind::GnuTLS;
    clientBackendOptions.minimumVersion = TlsVersion::TLS13;
    TlsBackendOptions serverBackendOptions;
    serverBackendOptions.backend        = gnuTLSServer ? TlsBackendKind::GnuTLS : TlsBackendKind::OpenSSL3;
    serverBackendOptions.minimumVersion = TlsVersion::TLS13;
    serverBackendOptions.requireServer  = true;
    TlsBackend clientBackend;
    TlsBackend serverBackend;
    SC_TRY(clientBackend.init(clientBackendOptions));
    SC_TRY(serverBackend.init(serverBackendOptions));
    TlsConnection client;
    TlsConnection server;
    SC_TRY(client.init(clientBackend));
    SC_TRY(server.init(serverBackend));
    const auto clientOptions = localhostClient(TlsVersion::TLS13, TlsVersion::TLS13);
    const auto serverOptions = localhostServer(TlsVersion::TLS13, TlsVersion::TLS13);
    SC_TRY(server.startServer(serverOptions));
    SC_TRY(client.startClient(clientOptions));
    char handshake[16384];
    SC_TRY(completeMemoryBIOHandshake(client, server, handshake));

    const auto exchange = [](TlsConnection& source, TlsConnection& target, Span<const char> message) -> Result
    {
        size_t consumed = 0;
        SC_TRY(source.consumePlaintext(message, consumed));
        SC_TRY(Result::Explicit(consumed == message.sizeInBytes()));
        char   wire[17];
        char   output[5];
        char   received[128];
        size_t used = 0;
        for (unsigned step = 0; step < 256; ++step)
        {
            SC_TRY(transferEncrypted(source, target, wire));
            size_t produced = 0;
            SC_TRY(target.producePlaintext(output, produced));
            SC_TRY(Result::Explicit(produced <= sizeof(received) - used));
            memcpy(received + used, output, produced);
            used += produced;
            SC_TRY(transferEncrypted(target, source, wire));
            SC_TRY(source.producePlaintext(output, produced));
            SC_TRY(Result::Explicit(produced == 0));
        }
        return Result::Explicit(bytesEqual({received, used}, message));
    };
    SC_TRY(exchange(client, server, {"before-client", 13}));
    SC_TRY(exchange(server, client, {"before-server", 13}));
    TlsConnection& initiator = serverInitiates ? server : client;
    TlsConnection& receiver  = serverInitiates ? client : server;
    SC_TRY(Result::Explicit(TlsTestHooks::requestKeyUpdate(initiator, true)));
    SC_TRY(exchange(initiator, receiver, {"after-update", 12}));
    SC_TRY(exchange(receiver, initiator, {"after-reciprocal-update", 23}));
    SC_TRY(Result::Explicit(client.getState() == TlsConnectionState::Connected and
                            server.getState() == TlsConnectionState::Connected));
    SC_TRY(client.close());
    SC_TRY(server.close());
    SC_TRY(clientBackend.close());
    return serverBackend.close();
}

static SC::Result expectGnuTLSTicketsBeforePlaintext()
{
    using namespace SC;
    TlsBackendOptions clientBackendOptions;
    clientBackendOptions.backend        = TlsBackendKind::GnuTLS;
    clientBackendOptions.minimumVersion = TlsVersion::TLS13;
    TlsBackendOptions serverBackendOptions;
    serverBackendOptions.backend        = TlsBackendKind::OpenSSL3;
    serverBackendOptions.minimumVersion = TlsVersion::TLS13;
    serverBackendOptions.requireServer  = true;
    TlsBackend clientBackend;
    TlsBackend serverBackend;
    SC_TRY(clientBackend.init(clientBackendOptions));
    SC_TRY(serverBackend.init(serverBackendOptions));
    TlsConnection client;
    TlsConnection server;
    SC_TRY(client.init(clientBackend));
    SC_TRY(server.init(serverBackend));
    const auto clientOptions = localhostClient(TlsVersion::TLS13, TlsVersion::TLS13);
    const auto serverOptions = localhostServer(TlsVersion::TLS13, TlsVersion::TLS13);
    SC_TRY(server.startServer(serverOptions));
    SC_TRY(client.startClient(clientOptions));
    char encrypted[16384];
    SC_TRY(completeMemoryBIOHandshake(client, server, encrypted));

    // Leave the server's post-handshake tickets queued before appending application data.
    static constexpr char message[] = "after-session-tickets";
    size_t                consumed  = 0;
    SC_TRY(server.consumePlaintext({message, sizeof(message) - 1}, consumed));
    SC_TRY(Result::Explicit(consumed == sizeof(message) - 1));
    size_t produced = 0;
    SC_TRY(server.produceEncrypted(encrypted, produced));
    size_t   offset  = 0;
    unsigned records = 0;
    while (offset < produced)
    {
        SC_TRY(Result::Explicit(produced - offset >= 5));
        const size_t length = (static_cast<unsigned char>(encrypted[offset + 3]) << 8) |
                              static_cast<unsigned char>(encrypted[offset + 4]);
        SC_TRY(Result::Explicit(length <= produced - offset - 5));
        offset += 5 + length;
        records++;
    }
    SC_TRY(Result::Explicit(records >= 2));
    SC_TRY(client.consumeEncrypted({encrypted, produced}, consumed));
    SC_TRY(Result::Explicit(consumed == produced));
    char plaintext[64];
    SC_TRY(client.producePlaintext(plaintext, produced));
    SC_TRY(Result::Explicit(bytesEqual({plaintext, produced}, {message, sizeof(message) - 1})));
    SC_TRY(client.producePlaintext(plaintext, produced));
    SC_TRY(Result::Explicit(produced == 0));
    SC_TRY(client.close());
    SC_TRY(server.close());
    SC_TRY(clientBackend.close());
    return serverBackend.close();
}

static SC::Result expectLinuxProtocolPair(bool gnuTLSServer, SC::TlsVersion clientVersion, SC::TlsVersion serverVersion,
                                          bool permitTLS12 = false)
{
    using namespace SC;
    TlsBackendOptions clientBackendOptions;
    clientBackendOptions.backend        = gnuTLSServer ? TlsBackendKind::OpenSSL3 : TlsBackendKind::GnuTLS;
    clientBackendOptions.minimumVersion = clientVersion;

    TlsBackendOptions serverBackendOptions;
    serverBackendOptions.backend        = gnuTLSServer ? TlsBackendKind::GnuTLS : TlsBackendKind::OpenSSL3;
    serverBackendOptions.minimumVersion = serverVersion;

    TlsBackend clientBackend;
    TlsBackend serverBackend;
    SC_TRY(clientBackend.init(clientBackendOptions));
    SC_TRY(serverBackend.init(serverBackendOptions));
    SC_TRY(Result::Explicit(clientBackend.getKind() == clientBackendOptions.backend and
                            serverBackend.getKind() == serverBackendOptions.backend));

    TlsConnection client;
    TlsConnection server;
    SC_TRY(client.init(clientBackend));
    SC_TRY(server.init(serverBackend));

    TlsClientOptions clientOptions;
    clientOptions.serverName     = "localhost";
    clientOptions.verifyMode     = TlsVerifyMode::VerifyPeer;
    clientOptions.caCertificates = {TestCertificate, sizeof(TestCertificate) - 1};
    clientOptions.minimumVersion = permitTLS12 ? TlsVersion::TLS12 : clientVersion;
    clientOptions.maximumVersion = clientVersion;

    TlsServerOptions serverOptions;
    serverOptions.certificate    = LocalhostIdentity;
    serverOptions.minimumVersion = permitTLS12 ? TlsVersion::TLS12 : serverVersion;
    serverOptions.maximumVersion = serverVersion;
    SC_TRY(server.startServer(serverOptions));
    SC_TRY(client.startClient(clientOptions));

    char         encryptedStorage[16384];
    const Result handshake = completeMemoryBIOHandshake(client, server, encryptedStorage);
    if (clientVersion != serverVersion and not permitTLS12)
    {
        SC_TRY(Result::Explicit(not handshake and handshake.category() == TlsResultCategory));
        SC_TRY(Result::Explicit(client.getState() == TlsConnectionState::Error or
                                server.getState() == TlsConnectionState::Error));
        size_t consumed = 99;
        SC_TRY(Result::Explicit(not client.consumePlaintext({"blocked", 7}, consumed) and consumed == 0));
        consumed = 99;
        SC_TRY(Result::Explicit(not server.consumePlaintext({"blocked", 7}, consumed) and consumed == 0));
        char   plaintext[16];
        size_t produced = 99;
        SC_TRY(Result::Explicit(not client.producePlaintext(plaintext, produced) and produced == 0));
        produced = 99;
        SC_TRY(Result::Explicit(not server.producePlaintext(plaintext, produced) and produced == 0));
    }
    else
    {
        SC_TRY(handshake);
        const TlsVersion negotiated = clientVersion < serverVersion ? clientVersion : serverVersion;
        SC_TRY(Result::Explicit(client.getInfo().negotiatedVersion == negotiated and
                                server.getInfo().negotiatedVersion == negotiated));
        SC_TRY(Result::Explicit(not client.getInfo().negotiatedProtocol.isEmpty() and
                                not server.getInfo().negotiatedProtocol.isEmpty()));
        auto exchange = [&](TlsConnection& source, TlsConnection& destination) -> Result
        {
            static constexpr char message[] = "version-pinned-plaintext";

            size_t consumed = 0;
            SC_TRY(source.consumePlaintext({message, sizeof(message) - 1}, consumed));
            SC_TRY(Result::Explicit(consumed == sizeof(message) - 1));
            char   plaintext[sizeof(message)];
            size_t produced = 0;
            for (int step = 0; step < 16 and produced == 0; ++step)
            {
                SC_TRY(transferEncrypted(source, destination, encryptedStorage));
                SC_TRY(destination.producePlaintext(plaintext, produced));
            }
            return Result::Explicit(bytesEqual({plaintext, produced}, {message, sizeof(message) - 1}));
        };
        SC_TRY(exchange(client, server));
        SC_TRY(exchange(server, client));
    }
    SC_TRY(client.close());
    SC_TRY(server.close());
    SC_TRY(clientBackend.close());
    return serverBackend.close();
}
#endif

struct TlsBoundaryMutation
{
    SC::uint32_t state;

    SC::uint32_t next()
    {
        state = state * 1664525u + 1013904223u;
        return state;
    }

    SC::size_t nextSize(SC::size_t maximum) { return maximum == 0 ? 0 : 1 + static_cast<SC::size_t>(next() % maximum); }
};

static SC::Result transferEncryptedMutated(SC::TlsConnection& source, SC::TlsConnection& destination,
                                           SC::Span<char> storage, TlsBoundaryMutation& mutation)
{
    const SC::size_t capacity = mutation.nextSize(storage.sizeInBytes());
    SC::size_t       produced = 0;
    SC_TRY(source.produceEncrypted({storage.data(), capacity}, produced));
    SC_TRY(SC::Result::Explicit(produced <= capacity));

    SC::size_t offset = 0;
    while (offset < produced)
    {
        const SC::size_t remaining = produced - offset;
        const SC::size_t chunkSize = mutation.nextSize(remaining);
        SC::size_t       consumed  = 0;
        SC_TRY(destination.consumeEncrypted({storage.data() + offset, chunkSize}, consumed));
        SC_TRY(SC::Result::Explicit(consumed > 0 and consumed <= chunkSize));
        offset += consumed;
    }
    return SC::Result(true);
}

static SC::Result completeMutatedMemoryBIOHandshake(SC::TlsConnection& client, SC::TlsConnection& server,
                                                    SC::Span<char> encryptedStorage, TlsBoundaryMutation& mutation)
{
    for (int idx = 0; idx < 512; ++idx)
    {
        SC_TRY(transferEncryptedMutated(client, server, encryptedStorage, mutation));
        if (client.getState() == SC::TlsConnectionState::Connected and
            server.getState() == SC::TlsConnectionState::Connected)
        {
            return SC::Result(true);
        }
        SC_TRY(transferEncryptedMutated(server, client, encryptedStorage, mutation));
        if (client.getState() == SC::TlsConnectionState::Connected and
            server.getState() == SC::TlsConnectionState::Connected)
        {
            return SC::Result(true);
        }
    }
    return SC::Result(false);
}

static SC::Result runOpenSSLBoundaryMutationSeed(SC::uint32_t seed)
{
    SC::TlsBackendOptions backendOptions;
    backendOptions.backend = SC::TlsBackendKind::OpenSSL3;

    SC::TlsBackend   clientBackend;
    SC::TlsBackend   serverBackend;
    const SC::Result clientBackendResult = clientBackend.init(backendOptions);
    const SC::Result serverBackendResult = serverBackend.init(backendOptions);
    if (not(clientBackendResult and serverBackendResult))
    {
        if (clientBackend.isInitialized())
        {
            SC_TRY(clientBackend.close());
        }
        if (serverBackend.isInitialized())
        {
            SC_TRY(serverBackend.close());
        }
        return SC::Result(false);
    }

    SC::TlsConnection client;
    SC::TlsConnection server;
    SC_TRY(client.init(clientBackend));
    SC_TRY(server.init(serverBackend));

    SC::TlsClientOptions clientOptions;
    clientOptions.serverName     = "localhost";
    clientOptions.verifyMode     = SC::TlsVerifyMode::VerifyPeer;
    clientOptions.caCertificates = {TestCertificate, sizeof(TestCertificate) - 1};

    SC::TlsServerOptions serverOptions;
    serverOptions.certificate = LocalhostIdentity;

    SC_TRY(server.startServer(serverOptions));
    SC_TRY(client.startClient(clientOptions));

    TlsBoundaryMutation mutation = {seed};
    char                encryptedStorage[4096];
    SC_TRY(completeMutatedMemoryBIOHandshake(client, server, {encryptedStorage, sizeof(encryptedStorage)}, mutation));
    SC_TRY(SC::Result::Explicit(client.getState() == SC::TlsConnectionState::Connected and
                                server.getState() == SC::TlsConnectionState::Connected));

    char expected[2048];
    for (SC::size_t idx = 0; idx < sizeof(expected); ++idx)
    {
        expected[idx] = static_cast<char>((idx * 31u + seed) & 0xffu);
    }

    char       received[sizeof(expected)] = {};
    SC::size_t inputOffset                = 0;
    SC::size_t outputOffset               = 0;
    for (int step = 0; step < 4096 and outputOffset < sizeof(received); ++step)
    {
        if (inputOffset < sizeof(expected))
        {
            const SC::size_t remaining = sizeof(expected) - inputOffset;
            const SC::size_t chunkSize = mutation.nextSize(remaining);
            SC::size_t       consumed  = 0;
            SC_TRY(client.consumePlaintext({expected + inputOffset, chunkSize}, consumed));
            SC_TRY(SC::Result::Explicit(consumed > 0 and consumed <= chunkSize));
            inputOffset += consumed;
        }

        SC_TRY(transferEncryptedMutated(client, server, {encryptedStorage, sizeof(encryptedStorage)}, mutation));

        for (;;)
        {
            const SC::size_t remaining = sizeof(received) - outputOffset;
            if (remaining == 0)
            {
                break;
            }
            const SC::size_t capacity = mutation.nextSize(remaining);
            SC::size_t       produced = 0;
            SC_TRY(server.producePlaintext({received + outputOffset, capacity}, produced));
            SC_TRY(SC::Result::Explicit(produced <= capacity));
            outputOffset += produced;
            if (produced == 0)
            {
                break;
            }
        }
    }

    SC_TRY(SC::Result::Explicit(inputOffset == sizeof(expected)));
    SC_TRY(SC::Result::Explicit(outputOffset == sizeof(received)));
    SC_TRY(SC::Result::Explicit(bytesEqual({received, sizeof(received)}, {expected, sizeof(expected)})));

    bool closeNotifyComplete = false;
    SC_TRY(client.closeNotify(closeNotifyComplete));
    SC_TRY(SC::Result::Explicit(closeNotifyComplete));
    for (int step = 0; step < 512 and not server.hasReceivedCloseNotify(); ++step)
    {
        SC_TRY(transferEncryptedMutated(client, server, {encryptedStorage, sizeof(encryptedStorage)}, mutation));
        char       unexpectedPlaintext[1];
        SC::size_t produced = 0;
        SC_TRY(server.producePlaintext({unexpectedPlaintext, sizeof(unexpectedPlaintext)}, produced));
        SC_TRY(SC::Result::Explicit(produced == 0));
    }
    SC_TRY(
        SC::Result::Explicit(server.hasReceivedCloseNotify() and server.getState() == SC::TlsConnectionState::Closing));

    closeNotifyComplete = false;
    SC_TRY(server.closeNotify(closeNotifyComplete));
    SC_TRY(SC::Result::Explicit(closeNotifyComplete and server.getState() == SC::TlsConnectionState::Closed));
    for (int step = 0; step < 512 and not client.hasReceivedCloseNotify(); ++step)
    {
        SC_TRY(transferEncryptedMutated(server, client, {encryptedStorage, sizeof(encryptedStorage)}, mutation));
        char       unexpectedPlaintext[1];
        SC::size_t produced = 0;
        SC_TRY(client.producePlaintext({unexpectedPlaintext, sizeof(unexpectedPlaintext)}, produced));
        SC_TRY(SC::Result::Explicit(produced == 0));
    }
    SC_TRY(
        SC::Result::Explicit(client.hasReceivedCloseNotify() and client.getState() == SC::TlsConnectionState::Closed));

    SC_TRY(client.close());
    SC_TRY(server.close());
    SC_TRY(clientBackend.close());
    return serverBackend.close();
}

static SC::Result expectSecureTransportRejectsUntrustedServer()
{
    SC::TlsBackendOptions clientBackendOptions;
    clientBackendOptions.backend = SC::TlsBackendKind::SecureTransport;

    SC::TlsBackendOptions serverBackendOptions;
    serverBackendOptions.backend = SC::TlsBackendKind::OpenSSL3;

    SC::TlsBackend clientBackend;
    SC::TlsBackend serverBackend;
    SC::Result     clientBackendResult = clientBackend.init(clientBackendOptions);
    SC::Result     serverBackendResult = serverBackend.init(serverBackendOptions);
    if (not(clientBackendResult and serverBackendResult))
    {
        if (clientBackend.isInitialized())
        {
            SC_TRY(clientBackend.close());
        }
        if (serverBackend.isInitialized())
        {
            SC_TRY(serverBackend.close());
        }
        return SC::Result(true);
    }

    SC::TlsConnection client;
    SC::TlsConnection server;
    SC_TRY(client.init(clientBackend));
    SC_TRY(server.init(serverBackend));

    SC::TlsClientOptions clientOptions;
    clientOptions.serverName     = "localhost";
    clientOptions.verifyMode     = SC::TlsVerifyMode::VerifyPeer;
    clientOptions.maximumVersion = SC::TlsVersion::TLS12;

    SC::TlsServerOptions serverOptions;
    serverOptions.certificate    = LocalhostIdentity;
    serverOptions.maximumVersion = SC::TlsVersion::TLS12;

    SC_TRY(server.startServer(serverOptions));
    SC_TRY(client.startClient(clientOptions));

    char             encryptedStorage[16384];
    const SC::Result handshake =
        completeMemoryBIOHandshake(client, server, {encryptedStorage, sizeof(encryptedStorage)});
    SC_TRY(SC::Result::Explicit(
        resultEquals(handshake, SC::Result::Error(SC::TlsResultCategory,
                                                  SC::TlsError::ConnectionSecureTransportPeerCertificateNotTrusted))));
    SC_TRY(SC::Result::Explicit(client.getState() == SC::TlsConnectionState::Error));

    SC_TRY(client.close());
    SC_TRY(server.close());
    SC_TRY(clientBackend.close());
    return serverBackend.close();
}

static bool bytesEqual(SC::Span<const char> left, SC::Span<const char> right)
{
    if (left.sizeInBytes() != right.sizeInBytes())
    {
        return false;
    }
    for (SC::size_t idx = 0; idx < left.sizeInBytes(); ++idx)
    {
        if (left[idx] != right[idx])
        {
            return false;
        }
    }
    return true;
}

// Native SSL policy caps leaf validity. Renew this fixture before 2027-10-02.
static constexpr const char AppleApiLocalhostCertificate[] = R"(-----BEGIN CERTIFICATE-----
MIIDTzCCAjegAwIBAgIUdCp9VzQ0UoRUUG9dH4k+L3M2SRIwDQYJKoZIhvcNAQEL
BQAwGDEWMBQGA1UEAwwNYXBpLmxvY2FsaG9zdDAeFw0yNjEwMDIwODU0NTBaFw0y
NzEwMDIwODU0NTBaMBgxFjAUBgNVBAMMDWFwaS5sb2NhbGhvc3QwggEiMA0GCSqG
SIb3DQEBAQUAA4IBDwAwggEKAoIBAQCnpLMEBM8WDKXWfw8KRAytavgs8aydedlP
WJ7LD5HnzZ9HRF+Q4mV44gGgb7ajhHDa8jxLkEQkTkpjBVjLLt17wJN0GxCyKYJc
OmTBwVtxL8YiYBoAaGi2PU/Oiau4LRXZJ+vTP5cThOr3Hxlv30QcwO/UZ8he2Qg6
UWSjTdG8sKhv1S6mhTzkO6Bw1lTvauHpinSaltWrONyNYfAixQNhaEAMB/uC5upb
OdE5AzvBz51t8pZpiJlAUT2z3DUu8i8/ZDlYgy4J9RtzspPm2cSQocpE+lMPWxk1
7rNUSjvIL8pw2HCE4Zu5VNCTbWzyQEAKlr+N/Le3FgkKgu3TYTPxAgMBAAGjgZAw
gY0wHQYDVR0OBBYEFNmY96XgBenMcDoWwOruQxWaeP8/MB8GA1UdIwQYMBaAFNmY
96XgBenMcDoWwOruQxWaeP8/MBgGA1UdEQQRMA+CDWFwaS5sb2NhbGhvc3QwEwYD
VR0lBAwwCgYIKwYBBQUHAwEwDgYDVR0PAQH/BAQDAgWgMAwGA1UdEwEB/wQCMAAw
DQYJKoZIhvcNAQELBQADggEBAH0KhCklUrtG3mpsiEeXySJWHZmj9XfgrnRA4uC8
+GDL+HKZF/IWQcfBFqb+zFvaSU09yeLzErwqw1GE3kmFjmL2ISlCnwO94tqD42RJ
bAh4w3+nvedxiFjzrUHPBmP7zb6/IFHzIQQq3OSH+UfVfSF3s0YPTPWcLIMheK+0
KYSEjGificIkKCX2V/Ff3ixLZCTORrsxKb72vnx8Y1q8QM+wX8k1hTd7sY20gRoO
GHWW1SbPKPn1D4hIZobyqsarw5p/hoNMU6ymeMFJu4E5BmNW435hlka81EbZsCCO
NEHxbOsZlM5cIZEDHRpCZYU8patfPTCFKqN3XONDeAawKPE=
-----END CERTIFICATE-----
)";

static SC::Result expectSecureTransportTrustsCustomCA(bool matchingAnchor = true, unsigned injectedFailure = 0)
{
    SC::TlsBackendOptions clientBackendOptions;
    clientBackendOptions.backend = SC::TlsBackendKind::SecureTransport;

    SC::TlsBackendOptions serverBackendOptions;
    serverBackendOptions.backend = SC::TlsBackendKind::OpenSSL3;

    SC::TlsBackend clientBackend;
    SC::TlsBackend serverBackend;
    SC::Result     clientBackendResult = clientBackend.init(clientBackendOptions);
    SC::Result     serverBackendResult = serverBackend.init(serverBackendOptions);
    if (not(clientBackendResult and serverBackendResult))
    {
        if (clientBackend.isInitialized())
        {
            SC_TRY(clientBackend.close());
        }
        if (serverBackend.isInitialized())
        {
            SC_TRY(serverBackend.close());
        }
        return SC::Result(true);
    }

    SC_TRY(SC::Result::Explicit(SC::TlsTestHooks::injectSecureTransportTrustFailure(clientBackend, injectedFailure)));
    const auto resetFailure =
        SC::MakeDeferred([&] { (void)SC::TlsTestHooks::injectSecureTransportTrustFailure(clientBackend, 0); });
    if (injectedFailure == 4 or injectedFailure == 15)
    {
        SC::TlsBackend otherBackend;
        SC_TRY(otherBackend.init(clientBackendOptions));
        SC_TRY(
            SC::Result::Explicit(SC::TlsTestHooks::injectSecureTransportTrustFailure(otherBackend, injectedFailure)));
        SC_TRY(SC::Result::Explicit(SC::TlsTestHooks::injectSecureTransportTrustFailure(otherBackend, 0)));
        SC_TRY(SC::Result::Explicit(SC::TlsTestHooks::injectSecureTransportTrustFailure(serverBackend, 0)));
        SC_TRY(otherBackend.close());
    }

    SC::TlsConnection client;
    SC::TlsConnection server;
    SC_TRY(client.init(clientBackend));
    SC_TRY(server.init(serverBackend));

    SC::TlsClientOptions clientOptions;
    clientOptions.serverName     = "api.localhost";
    clientOptions.verifyMode     = SC::TlsVerifyMode::VerifyPeer;
    clientOptions.maximumVersion = SC::TlsVersion::TLS12;
    clientOptions.caCertificates = {AppleApiLocalhostCertificate, sizeof(AppleApiLocalhostCertificate) - 1};
    if (not matchingAnchor)
        clientOptions.caCertificates = {TestCertificate, sizeof(TestCertificate) - 1};

    SC::TlsServerOptions serverOptions;
    serverOptions.certificate.pemCertificateChain = {AppleApiLocalhostCertificate,
                                                     sizeof(AppleApiLocalhostCertificate) - 1};
    serverOptions.certificate.pemPrivateKey       = {ApiLocalhostPrivateKey, sizeof(ApiLocalhostPrivateKey) - 1};
    serverOptions.maximumVersion                  = SC::TlsVersion::TLS12;

    SC_TRY(server.startServer(serverOptions));
    const SC::Result startResult = client.startClient(clientOptions);

    char             encryptedStorage[16384];
    const SC::Result handshake =
        startResult ? completeMemoryBIOHandshake(client, server, {encryptedStorage, sizeof(encryptedStorage)})
                    : startResult;
    if (not matchingAnchor or injectedFailure != 0)
    {
        SC::TlsError expected = SC::TlsError::ConnectionSecureTransportPeerCertificateNotTrusted;
        if (injectedFailure == 1)
            expected = SC::TlsError::ConnectionSecureTransportPeerTrustCopyFailed;
        else if (injectedFailure == 2 or injectedFailure == 3)
            expected = SC::TlsError::ConnectionSecureTransportTrustedRootsSetupFailed;
        else if (injectedFailure == 4)
            expected = SC::TlsError::ConnectionSecureTransportAuthenticationNotVerified;
        else if (injectedFailure == 6)
            expected = SC::TlsError::ConnectionSecureTransportContextCreationFailed;
        else if (injectedFailure == 7)
            expected = SC::TlsError::ConnectionSecureTransportCADataAllocationFailed;
        else if (injectedFailure == 8)
            expected = SC::TlsError::ConnectionSecureTransportIOSetupFailed;
        else if (injectedFailure == 9)
            expected = SC::TlsError::ConnectionSecureTransportConnectionSetupFailed;
        else if (injectedFailure == 10)
            expected = SC::TlsError::ConnectionSecureTransportServerNameSetupFailed;
        else if (injectedFailure == 11)
            expected = SC::TlsError::ConnectionSecureTransportMinimumVersionSetupFailed;
        else if (injectedFailure == 12)
            expected = SC::TlsError::ConnectionSecureTransportMaximumVersionSetupFailed;
        else if (injectedFailure == 13)
            expected = SC::TlsError::ConnectionSecureTransportVerificationSetupFailed;
        else if (injectedFailure == 14 or injectedFailure == 15)
            expected = SC::TlsError::ConnectionSecureTransportCACertificateImportFailed;
        SC_TRY(SC::Result::Explicit(resultEquals(handshake, SC::Result::Error(SC::TlsResultCategory, expected))));
        SC_TRY(SC::Result::Explicit(client.getState() == SC::TlsConnectionState::Error));
        size_t processed = 99;
        SC_TRY(SC::Result::Explicit(not client.consumePlaintext({"must-not-send", 13}, processed) and processed == 0));
        char plaintextStorage[16];
        processed = 99;
        SC_TRY(SC::Result::Explicit(not client.producePlaintext(plaintextStorage, processed) and processed == 0));
        SC_TRY(SC::Result::Explicit(not clientBackend.close()));
        if (injectedFailure == 15)
            SC_TRY(SC::Result::Explicit(SC::TlsTestHooks::importedRootsWereReleased(clientBackend)));
        SC_TRY(client.close());
        SC_TRY(server.close());
        {
            SC_TRY(SC::Result::Explicit(SC::TlsTestHooks::injectSecureTransportTrustFailure(clientBackend, 0)));
            clientOptions.caCertificates = {AppleApiLocalhostCertificate, sizeof(AppleApiLocalhostCertificate) - 1};
            SC_TRY(client.init(clientBackend));
            SC_TRY(server.init(serverBackend));
            SC_TRY(server.startServer(serverOptions));
            SC_TRY(client.startClient(clientOptions));
            SC_TRY(completeMemoryBIOHandshake(client, server, {encryptedStorage, sizeof(encryptedStorage)}));
            SC_TRY(SC::Result::Explicit(client.getState() == SC::TlsConnectionState::Connected));
            static constexpr char reusedPlaintext[] = "after-trust-failure";
            SC_TRY(client.consumePlaintext({reusedPlaintext, sizeof(reusedPlaintext) - 1}, processed));
            SC_TRY(SC::Result::Explicit(processed == sizeof(reusedPlaintext) - 1));
            SC_TRY(transferEncrypted(client, server, {encryptedStorage, sizeof(encryptedStorage)}));
            char received[sizeof(reusedPlaintext)];
            SC_TRY(server.producePlaintext(received, processed));
            SC_TRY(SC::Result::Explicit(
                bytesEqual({received, processed}, {reusedPlaintext, sizeof(reusedPlaintext) - 1})));
            SC_TRY(server.consumePlaintext({reusedPlaintext, sizeof(reusedPlaintext) - 1}, processed));
            SC_TRY(SC::Result::Explicit(processed == sizeof(reusedPlaintext) - 1));
            SC_TRY(transferEncrypted(server, client, {encryptedStorage, sizeof(encryptedStorage)}));
            processed = 0;
            SC_TRY(client.producePlaintext(received, processed));
            SC_TRY(SC::Result::Explicit(
                bytesEqual({received, processed}, {reusedPlaintext, sizeof(reusedPlaintext) - 1})));
            SC_TRY(client.close());
            SC_TRY(server.close());

            // A successful reuse must not leave verification disabled for the next connection.
            clientOptions.caCertificates = {TestCertificate, sizeof(TestCertificate) - 1};
            SC_TRY(client.init(clientBackend));
            SC_TRY(server.init(serverBackend));
            SC_TRY(server.startServer(serverOptions));
            SC_TRY(client.startClient(clientOptions));
            const SC::Result rejectedAfterReuse =
                completeMemoryBIOHandshake(client, server, {encryptedStorage, sizeof(encryptedStorage)});
            SC_TRY(SC::Result::Explicit(rejectedAfterReuse.isError(
                SC::TlsResultCategory, SC::TlsError::ConnectionSecureTransportPeerCertificateNotTrusted)));
            SC_TRY(SC::Result::Explicit(client.getState() == SC::TlsConnectionState::Error));
            processed = 99;
            SC_TRY(
                SC::Result::Explicit(not client.consumePlaintext({"must-not-send", 13}, processed) and processed == 0));
            processed = 99;
            SC_TRY(SC::Result::Explicit(not client.producePlaintext(received, processed) and processed == 0));
            SC_TRY(client.close());
            SC_TRY(server.close());
        }
        SC_TRY(clientBackend.close());
        return serverBackend.close();
    }
    SC_TRY(handshake);
    SC_TRY(SC::Result::Explicit(client.getState() == SC::TlsConnectionState::Connected));

    const char plaintext[] = "verified-secure-transport";
    size_t     consumed    = 0;
    SC_TRY(client.consumePlaintext({plaintext, sizeof(plaintext) - 1}, consumed));
    SC_TRY(SC::Result::Explicit(consumed == sizeof(plaintext) - 1));
    SC_TRY(transferEncrypted(client, server, {encryptedStorage, sizeof(encryptedStorage)}));

    char   decrypted[64];
    size_t produced = 0;
    SC_TRY(server.producePlaintext({decrypted, sizeof(decrypted)}, produced));
    SC_TRY(SC::Result::Explicit(bytesEqual({decrypted, produced}, {plaintext, sizeof(plaintext) - 1})));

    SC_TRY(client.close());
    SC_TRY(server.close());
    SC_TRY(clientBackend.close());
    return serverBackend.close();
}

static SC::Result parseHttpOkResponse(SC::Span<const char> response, SC::Span<const char> expectedBody)
{
    SC::HttpParser parser;
    parser.type = SC::HttpParser::Type::Response;

    SC::Span<const char> remaining = response;
    bool                 sawBody   = false;
    while (parser.state != SC::HttpParser::State::Finished)
    {
        SC::size_t           readBytes = 0;
        SC::Span<const char> parsedData;
        SC_TRY(parser.parse(remaining, readBytes, parsedData));
        if (parser.state == SC::HttpParser::State::Result and parser.token == SC::HttpParser::Token::Body)
        {
            sawBody = true;
            SC_TRY(SC::Result::Explicit(bytesEqual(parsedData, expectedBody)));
        }
        SC_TRY(SC::Result::Explicit(readBytes <= remaining.sizeInBytes()));
        SC_TRY(SC::Result::Explicit(readBytes != 0 or parser.state == SC::HttpParser::State::Finished));
        SC_TRY(remaining.sliceStart(readBytes, remaining));
    }
    SC_TRY(SC::Result::Explicit(parser.statusCode == 200));
    SC_TRY(SC::Result::Explicit(parser.contentLength == expectedBody.sizeInBytes()));
    SC_TRY(SC::Result::Explicit(sawBody));
    return SC::Result(true);
}

template <SC::size_t Size>
static void fillRepeatedCertificateChain(char (&certificateChain)[Size])
{
    static_assert(Size == (sizeof(TestCertificate) - 1) * 2, "Unexpected test certificate chain size");
    for (SC::size_t idx = 0; idx < sizeof(TestCertificate) - 1; ++idx)
    {
        certificateChain[idx]                               = TestCertificate[idx];
        certificateChain[idx + sizeof(TestCertificate) - 1] = TestCertificate[idx];
    }
}

static SC::Result writeProducedEncrypted(SC::TlsConnection& connection, SC::SocketClient& socket,
                                         SC::Span<char> storage)
{
    for (;;)
    {
        SC::size_t produced = 0;
        SC_TRY(connection.produceEncrypted(storage, produced));
        if (produced == 0)
        {
            return SC::Result(true);
        }
        SC_TRY(socket.write({storage.data(), produced}));
        if (produced < storage.sizeInBytes())
        {
            return SC::Result(true);
        }
    }
}

static SC::Result readEncryptedFromSocket(SC::SocketClient& socket, SC::TlsConnection& connection,
                                          SC::Span<char> storage, SC::int64_t timeoutMilliseconds, bool& readBytes)
{
    readBytes = false;

    SC::Span<char> readData;
    const auto     result = socket.readWithTimeout(storage, readData, timeoutMilliseconds);
    if (not result)
    {
        return SC::Result(true);
    }
    if (readData.empty())
    {
        return SC::Result(true);
    }

    SC::size_t consumed = 0;
    SC_TRY(connection.consumeEncrypted(readData, consumed));
    SC_TRY(SC::Result::Explicit(consumed == readData.sizeInBytes()));
    readBytes = true;
    return SC::Result(true);
}

static SC::Result runOpenSSLSocketServer(SC::SocketServer& server, SC::SocketFlags::AddressFamily family)
{
    SC::TlsBackendOptions backendOptions;
    backendOptions.backend = SC::TlsBackendKind::OpenSSL3;

    SC::TlsBackend backend;
    SC_TRY(backend.init(backendOptions));

    SC::TlsConnection connection;
    SC_TRY(connection.init(backend));

    SC::TlsServerOptions serverOptions;
    serverOptions.maximumVersion = SC::TlsVersion::TLS12;
    serverOptions.certificate    = LocalhostIdentity;
    SC_TRY(connection.startServer(serverOptions));

    SC::SocketDescriptor acceptedSocket;
    SC_TRY(server.accept(family, acceptedSocket));
    SC::SocketClient socket(acceptedSocket);

    char encryptedStorage[16384];
    char plaintextStorage[512];
    bool responseQueued = false;
    for (int idx = 0; idx < 200; ++idx)
    {
        SC_TRY(writeProducedEncrypted(connection, socket, {encryptedStorage, sizeof(encryptedStorage)}));

        bool readBytes = false;
        SC_TRY(
            readEncryptedFromSocket(socket, connection, {encryptedStorage, sizeof(encryptedStorage)}, 20, readBytes));
        SC_TRY(writeProducedEncrypted(connection, socket, {encryptedStorage, sizeof(encryptedStorage)}));

        if (connection.getState() == SC::TlsConnectionState::Connected and not responseQueued)
        {
            SC::size_t produced = 0;
            SC_TRY(connection.producePlaintext({plaintextStorage, sizeof(plaintextStorage)}, produced));
            if (produced > 0)
            {
                const char response[] = "HTTP/1.1 200 OK\r\n"
                                        "Content-Length: 6\r\n"
                                        "Connection: close\r\n"
                                        "\r\n"
                                        "SOCKET";
                SC::size_t consumed   = 0;
                SC_TRY(connection.consumePlaintext({response, sizeof(response) - 1}, consumed));
                SC_TRY(SC::Result::Explicit(consumed == sizeof(response) - 1));
                responseQueued = true;
                SC_TRY(writeProducedEncrypted(connection, socket, {encryptedStorage, sizeof(encryptedStorage)}));
                break;
            }
        }
        if (not readBytes)
        {
            SC::Thread::Sleep(1);
        }
    }

    SC_TRY(SC::Result::Explicit(responseQueued));
    bool closeNotifyComplete = false;
    SC_TRY(connection.closeNotify(closeNotifyComplete));
    SC_TRY(SC::Result::Explicit(closeNotifyComplete));
    SC_TRY(writeProducedEncrypted(connection, socket, {encryptedStorage, sizeof(encryptedStorage)}));
    SC::Thread::Sleep(20);
    SC_TRY(connection.close());
    SC_TRY(acceptedSocket.close());
    SC_TRY(backend.close());
    return SC::Result(true);
}

struct TlsSocketServerFixture
{
    SC::SocketDescriptor socket;
    SC::SocketServer     server{socket};

    SC::SocketFlags::AddressFamily family = SC::SocketFlags::AddressFamilyIPV4;
    SC::Result                     result = SC::Result(false);
    SC::Thread                     thread;

    SC::Result start(SC::StringSpan address, SC::uint16_t port, const SC::native_char_t* threadName)
    {
        SC::SocketIPAddress nativeAddress;
        SC_TRY(nativeAddress.fromAddressPort(address, port));
        family = nativeAddress.getAddressFamily();
        SC_TRY(socket.create(family));
        SC_TRY(server.bind(nativeAddress));
        SC_TRY(server.listen(1));
        return thread.start(
            [this, threadName](SC::Thread& runningThread)
            {
                runningThread.setThreadName(threadName);
                result = runOpenSSLSocketServer(server, family);
            });
    }
};

#if SC_PLATFORM_WINDOWS
static SC::Result waitSchannelSocket(const SC::SocketDescriptor& socket, bool writing, ULONGLONG deadline)
{
    const ULONGLONG now = ::GetTickCount64();
    SC_TRY(SC::Result::Explicit(now < deadline));
    SC::SocketDescriptor::Handle handle;
    SC_TRY(socket.get(handle, SC::Result(false)));
    fd_set descriptors;
    FD_ZERO(&descriptors);
    FD_SET(static_cast<SOCKET>(handle), &descriptors);
    const ULONGLONG remaining = deadline - now;
    timeval         timeout   = {static_cast<long>(remaining / 1000), static_cast<long>((remaining % 1000) * 1000)};
    return SC::Result::Explicit(
        ::select(0, writing ? nullptr : &descriptors, writing ? &descriptors : nullptr, nullptr, &timeout) == 1);
}

static SC::Result runSchannelSystemTrustSmoke(SC::uint16_t loopbackPort = 0, bool wrongHostname = false,
                                              bool requireClose = false, bool publicDefaults = false)
{
    const auto          expectedVersion = publicDefaults ? SC::TlsVersion::TLS12 : SC::TlsVersion::TLS13;
    const char*         label = publicDefaults ? "SCHANNEL-PUBLIC-TLS12-SYSTEM-TRUST" : "SCHANNEL-TLS13-SYSTEM-TRUST";
    const bool          expectRejection = loopbackPort != 0 or wrongHostname;
    const ULONGLONG     deadline        = GetTickCount64() + 12000;
    char                address[32];
    size_t              addressSize = 0;
    SC::SocketIPAddress target;
    if (loopbackPort == 0)
    {
        SC_TRY(
            SC::Result::Explicit(getenv_s(&addressSize, address, sizeof(address), "SC_TLS13_SYSTEM_TRUST_IPV4") == 0 and
                                 addressSize > 1 and addressSize <= sizeof(address)));
        SC_TRY(target.fromAddressPort(SC::StringSpan::fromNullTerminated(address, SC::StringEncoding::Ascii), 443));
    }
    else
    {
        SC_TRY(target.fromAddressPort("127.0.0.1", loopbackPort));
    }

    SC::SocketDescriptor descriptor;
    SC_TRY(descriptor.create(SC::SocketFlags::AddressFamilyIPV4));
    SC_TRY(descriptor.setBlocking(false));
    SC::SocketDescriptor::Handle handle;
    SC_TRY(descriptor.get(handle, SC::Result(false)));
    const auto             socket = static_cast<SOCKET>(handle);
    SC::SocketClient       client(descriptor);
    const SC::ResultSocket connected = client.connect(target);
    if (not connected)
    {
        SC_TRY(SC::Result::Explicit(connected.contextKind == SC::SocketErrorContextKind::NativeError and
                                    connected.context.nativeError == WSAEWOULDBLOCK));
        SC_TRY(waitSchannelSocket(descriptor, true, deadline));
        int error = 0;
        int size  = sizeof(error);
        SC_TRY(SC::Result::Explicit(
            getsockopt(socket, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&error), &size) == 0 and error == 0));
    }

    SC::TlsBackendOptions backendOptions;
    backendOptions.backend        = SC::TlsBackendKind::Schannel;
    backendOptions.minimumVersion = expectedVersion;
    SC::TlsBackend backend;
    SC_TRY(backend.init(backendOptions));
    SC_TRY(SC::Result::Explicit(publicDefaults or backend.getCapabilities().supportsTLS13));
    SC::TlsConnection connection;
    SC_TRY(connection.init(backend));
    SC::TlsClientOptions options;
    options.serverName = loopbackPort    ? SC::StringSpan("localhost")
                         : wrongHostname ? SC::StringSpan("wrong-host.testserver.host")
                                         : SC::StringSpan("www.cloudflare.com");
    options.verifyMode = SC::TlsVerifyMode::VerifyPeer;
    if (not publicDefaults)
    {
        options.minimumVersion = SC::TlsVersion::TLS13;
        options.maximumVersion = SC::TlsVersion::TLS13;
    }
    SC_TRY(connection.startClient(options));

    char       encrypted[16384];
    char       header[8192];
    const auto flush = [&](bool& progress) -> SC::Result
    {
        size_t produced = 0;
        SC_TRY(connection.produceEncrypted(encrypted, produced));
        progress = produced != 0;
        for (size_t sent = 0; sent < produced;)
        {
            SC_TRY(waitSchannelSocket(descriptor, true, deadline));
            const int count = ::send(socket, encrypted + sent, static_cast<int>(produced - sent), 0);
            SC_TRY(SC::Result::Explicit(count > 0));
            sent += static_cast<size_t>(count);
        }
        return SC::Result(true);
    };
    size_t used           = 0;
    bool   requested      = false;
    bool   receivedHeader = false;
    for (unsigned step = 0; step < 128; ++step)
    {
        SC_TRY(SC::Result::Explicit(GetTickCount64() < deadline));
        bool progress = false;
        SC_TRY(flush(progress));
        if (progress)
            continue;
        if (connection.getState() == SC::TlsConnectionState::Connected or
            connection.getState() == SC::TlsConnectionState::Closing)
        {
            SC_TRY(SC::Result::Explicit(not expectRejection));
            if (not requested)
            {
                SC_TRY(SC::Result::Explicit(connection.getInfo().backend == SC::TlsBackendKind::Schannel and
                                            connection.getInfo().negotiatedVersion == expectedVersion));
                printf("%s authenticated\n", label);
                constexpr char request[] =
                    "HEAD /cdn-cgi/trace HTTP/1.1\r\nHost: www.cloudflare.com\r\nConnection: close\r\n\r\n";
                size_t consumed = 0;
                SC_TRY(connection.consumePlaintext({request, sizeof(request) - 1}, consumed));
                SC_TRY(SC::Result::Explicit(consumed == sizeof(request) - 1));
                requested = true;
                continue;
            }
            SC_TRY(SC::Result::Explicit(used < sizeof(header)));
            size_t produced = 0;
            SC_TRY(connection.producePlaintext({header + used, sizeof(header) - used}, produced));
            if (receivedHeader)
            {
                SC_TRY(SC::Result::Explicit(produced == 0));
            }
            used += produced;
            for (size_t end = 4; not receivedHeader and end <= used; ++end)
            {
                if (memcmp(header + end - 4, "\r\n\r\n", 4) == 0)
                {
                    SC_TRY(SC::Result::Explicit(end >= 16 and memcmp(header, "HTTP/1.1 ", 9) == 0 and
                                                header[9] >= '1' and header[9] <= '5' and header[10] >= '0' and
                                                header[10] <= '9' and header[11] >= '0' and header[11] <= '9'));
                    printf("%s HTTP %.3s\n", label, header + 9);
                    if (not requireClose)
                        return SC::Result(true);
                    SC_TRY(SC::Result::Explicit(end == used));
                    receivedHeader = true;
                }
            }
            if (requireClose and connection.hasReceivedCloseNotify())
            {
                SC_TRY(SC::Result::Explicit(receivedHeader));
                bool closed    = false;
                bool sentClose = false;
                for (unsigned drain = 0; drain < 32 and not closed; ++drain)
                {
                    SC_TRY(SC::Result::Explicit(GetTickCount64() < deadline));
                    SC_TRY(connection.closeSession(closed));
                    SC_TRY(flush(progress));
                    sentClose = sentClose or progress;
                    SC_TRY(SC::Result::Explicit(closed or progress));
                }
                SC_TRY(SC::Result::Explicit(closed and sentClose and connection.hasReceivedCloseNotify()));
                SC_TRY(connection.close());
                SC_TRY(descriptor.close());
                SC_TRY(backend.close());
                printf("%s received close_notify and sent close response\n", label);
                return SC::Result(true);
            }
            SC_TRY(flush(progress));
            if (produced != 0 or progress)
                continue;
        }
        SC_TRY(waitSchannelSocket(descriptor, false, deadline));
        const int count = ::recv(socket, encrypted, sizeof(encrypted), 0);
        if (requireClose and count == 0)
        {
            printf("%s TCP EOF before verified close_notify\n", label);
            fflush(stdout);
        }
        SC_TRY(SC::Result::Explicit(count > 0));
        size_t     consumed = 0;
        const auto result   = connection.consumeEncrypted({encrypted, static_cast<size_t>(count)}, consumed);
        if (expectRejection and not result)
        {
            SC_TRY(SC::Result::Explicit(connection.getState() == SC::TlsConnectionState::Error));
        }
        SC_TRY(result);
        SC_TRY(SC::Result::Explicit(consumed == static_cast<size_t>(count)));
    }
    return SC::Result(false);
}

static SC::Result runSchannelTLS13IndependentServer(SC::uint16_t port)
{
    const ULONGLONG                deadline = ::GetTickCount64() + 15000;
    static TlsTestBorrowedIdentity fixture;
    SC_TRY(SC::Result::Explicit(fixture.load()));
    SC::TlsBackendOptions backendOptions;
    backendOptions.backend        = SC::TlsBackendKind::Schannel;
    backendOptions.requireServer  = true;
    backendOptions.minimumVersion = SC::TlsVersion::TLS13;
    SC::TlsBackend backend;
    SC_TRY(backend.init(backendOptions));
    SC::TlsConnection connection;
    SC_TRY(connection.init(backend));
    const char* phase        = "server-start";
    bool        completeRun  = false;
    const auto  traceFailure = SC::MakeDeferred(
        [&]
        {
            if (not completeRun)
                printf("SCHANNEL-NATIVE-TLS13-SERVER-FAILED phase=%s state=%u\n", phase,
                        static_cast<unsigned>(connection.getState()));
        });
    SC::TlsServerOptions options;
    options.minimumVersion           = SC::TlsVersion::TLS13;
    options.maximumVersion           = SC::TlsVersion::TLS13;
    options.schannelBorrowedIdentity = fixture.identity;
    SC_TRY(connection.startServer(options));

    phase = "listen";
    SC::SocketIPAddress address;
    SC_TRY(address.fromAddressPort("127.0.0.1", port));
    SC::SocketDescriptor listener;
    SC_TRY(listener.create(address.getAddressFamily()));
    SC::SocketServer server(listener);
    SC_TRY(server.bind(address));
    SC_TRY(server.listen(1));
    char readyPath[1024];
    char readyToken[128];
    SC_TRY(SC::Result::Explicit(
        TlsTestBorrowedIdentity::environment("SC_TLS13_READY_PATH", readyPath, sizeof(readyPath))));
    SC_TRY(SC::Result::Explicit(
        TlsTestBorrowedIdentity::environment("SC_TLS13_READY_TOKEN", readyToken, sizeof(readyToken))));
    HANDLE marker =
        ::CreateFileA(readyPath, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    SC_TRY(SC::Result::Explicit(marker != INVALID_HANDLE_VALUE));
    DWORD       written   = 0;
    const DWORD tokenSize = static_cast<DWORD>(strlen(readyToken));
    const bool  marked    = ::WriteFile(marker, readyToken, tokenSize, &written, nullptr) and written == tokenSize and
                        ::FlushFileBuffers(marker);
    const bool markerClosed = ::CloseHandle(marker) != FALSE;
    SC_TRY(SC::Result::Explicit(marked and markerClosed));
    phase = "accept";
    SC_TRY(waitSchannelSocket(listener, false, deadline));
    SC::SocketDescriptor accepted;
    SC_TRY(server.accept(accepted));
    SC::SocketDescriptor::Handle handle;
    SC_TRY(accepted.get(handle, SC::Result(false)));
    SC::SocketClient socket(accepted);

    char encrypted[4096];
    char request[64];

    const char expected[] = "SC-TLS13-REQUEST\n";
    const char response[] = "SC-TLS13-RESPONSE\n";

    size_t used = 0;

    bool replied       = false;
    bool metadata      = false;
    bool sessionClosed = false;

    const auto flush = [&](bool& progress) -> SC::Result
    {
        progress = false;
        for (unsigned drain = 0; drain < 32; ++drain)
        {
            size_t produced = 0;
            SC_TRY(connection.produceEncrypted(encrypted, produced));
            if (produced == 0)
                return SC::Result(true);
            SC_TRY(waitSchannelSocket(accepted, true, deadline));
            const ULONGLONG now = ::GetTickCount64();
            SC_TRY(SC::Result::Explicit(now < deadline));
            const DWORD remaining   = static_cast<DWORD>(deadline - now);
            const DWORD sendTimeout = remaining < 2000 ? remaining : 2000;
            SC_TRY(SC::Result::Explicit(::setsockopt(static_cast<SOCKET>(handle), SOL_SOCKET, SO_SNDTIMEO,
                                                     reinterpret_cast<const char*>(&sendTimeout),
                                                     sizeof(sendTimeout)) == 0));
            SC_TRY(socket.write({encrypted, produced}));
            SC_TRY(SC::Result::Explicit(::GetTickCount64() < deadline));
            progress = true;
        }
        return SC::Result(false);
    };
    while (::GetTickCount64() < deadline)
    {
        phase         = "record-progress";
        bool progress = false;
        SC_TRY(flush(progress));
        if (connection.getState() == SC::TlsConnectionState::Connected or
            connection.getState() == SC::TlsConnectionState::Closing)
        {
            const auto& info = connection.getInfo();
            SC_TRY(SC::Result::Explicit(info.backend == SC::TlsBackendKind::Schannel and
                                        info.negotiatedVersion == SC::TlsVersion::TLS13));
            metadata = true;
            for (unsigned drain = 0; drain < 32; ++drain)
            {
                size_t produced = 0;
                SC_TRY(connection.producePlaintext({request + used, sizeof(request) - used}, produced));
                used += produced;
                SC_TRY(SC::Result::Explicit(used <= sizeof(expected) - 1));
                if (used == sizeof(expected) - 1 and not replied)
                {
                    phase = "reply";
                    SC_TRY(SC::Result::Explicit(memcmp(request, expected, used) == 0));
                    size_t consumed = 0;
                    SC_TRY(connection.consumePlaintext({response, sizeof(response) - 1}, consumed));
                    SC_TRY(SC::Result::Explicit(consumed == sizeof(response) - 1));
                    replied = true;
                }
                bool outputProgress = false;
                SC_TRY(flush(outputProgress));
                progress = progress or produced != 0 or outputProgress;
                if (connection.hasReceivedCloseNotify() or (produced == 0 and not outputProgress))
                    break;
            }
        }
        if (connection.hasReceivedCloseNotify())
        {
            phase = "session-close";
            for (unsigned drain = 0; drain < 32 and not sessionClosed; ++drain)
            {
                SC_TRY(SC::Result::Explicit(::GetTickCount64() < deadline));
                SC_TRY(connection.closeSession(sessionClosed));
                bool outputProgress = false;
                SC_TRY(flush(outputProgress));
                SC_TRY(SC::Result::Explicit(sessionClosed or outputProgress));
            }
            break;
        }
        if (progress)
            continue;
        SC_TRY(waitSchannelSocket(accepted, false, deadline));
        SC::Span<char> input;
        SC_TRY(socket.read(encrypted, input));
        SC_TRY(SC::Result::Explicit(not input.empty()));
        size_t consumed = 0;
        SC_TRY(connection.consumeEncrypted(input, consumed));
        SC_TRY(SC::Result::Explicit(consumed == input.sizeInBytes()));
    }
    phase = "teardown";
    SC_TRY(SC::Result::Explicit(metadata and replied and sessionClosed and connection.hasReceivedCloseNotify()));
    SC_TRY(connection.close());
    SC_TRY(accepted.close());
    SC_TRY(listener.close());
    SC_TRY(backend.close());
    SC_TRY(SC::Result::Explicit(::GetTickCount64() < deadline));
    completeRun = true;
    printf("SCHANNEL-NATIVE-TLS13-SERVER-PASSED exact-request-response peer-close-notify\n");
    return SC::Result(true);
}
#endif

struct FixedTlsCollector
{
    SC::AsyncReadableStream* stream = nullptr;

    SC::Span<char> storage;
    SC::size_t     used  = 0;
    bool           valid = true;

    SC::Result append(SC::Span<const char> data)
    {
        SC_TRY(SC::Result::Explicit(used + data.sizeInBytes() <= storage.sizeInBytes()));
        memcpy(storage.data() + used, data.data(), data.sizeInBytes());
        used += data.sizeInBytes();
        return SC::Result(true);
    }

    void onData(SC::AsyncBufferView::ID bufferID)
    {
        SC::Span<const char> data;
        if (stream == nullptr or not stream->getBuffersPool().getReadableData(bufferID, data) or not append(data))
        {
            valid = false;
        }
    }

    [[nodiscard]] SC::Span<const char> view() const { return {storage.data(), used}; }
};

struct TlsHttpBodyCollector
{
    SC::AsyncReadableStream*     readable = nullptr;
    SC::HttpAsyncClientResponse* response = nullptr;

    SC::Span<char> storage;
    SC::size_t     used  = 0;
    bool           valid = true;
    bool           ended = false;

    SC::Function<void(SC::HttpAsyncClientResponse&)> onEndCallback;

    SC::Result append(SC::Span<const char> data)
    {
        SC_TRY(SC::Result::Explicit(used + data.sizeInBytes() <= storage.sizeInBytes()));
        memcpy(storage.data() + used, data.data(), data.sizeInBytes());
        used += data.sizeInBytes();
        return SC::Result(true);
    }

    void attach(SC::HttpAsyncClientResponse&                       newResponse,
                SC::Function<void(SC::HttpAsyncClientResponse&)>&& newOnEndCallback = {})
    {
        response      = &newResponse;
        readable      = &newResponse.getReadableStream();
        used          = 0;
        valid         = true;
        ended         = false;
        onEndCallback = SC::move(newOnEndCallback);

        const bool addedData =
            readable->eventData.addListener<TlsHttpBodyCollector, &TlsHttpBodyCollector::onData>(*this);
        SC_TESTING_ASSERT_RELEASE(addedData);
        const bool addedEnd = readable->eventEnd.addListener<TlsHttpBodyCollector, &TlsHttpBodyCollector::onEnd>(*this);
        SC_TESTING_ASSERT_RELEASE(addedEnd);
    }

    void detach()
    {
        if (readable != nullptr)
        {
            (void)readable->eventData.removeListener<TlsHttpBodyCollector, &TlsHttpBodyCollector::onData>(*this);
            (void)readable->eventEnd.removeListener<TlsHttpBodyCollector, &TlsHttpBodyCollector::onEnd>(*this);
        }
        readable      = nullptr;
        response      = nullptr;
        onEndCallback = {};
    }

    void onData(SC::AsyncBufferView::ID bufferID)
    {
        SC::Span<const char> data;
        if (readable == nullptr or not readable->getBuffersPool().getReadableData(bufferID, data) or not append(data))
        {
            valid = false;
        }
    }

    void onEnd()
    {
        ended                                  = true;
        SC::HttpAsyncClientResponse* completed = response;
        if (onEndCallback.isValid() and completed != nullptr)
        {
            onEndCallback(*completed);
        }
        detach();
    }

    [[nodiscard]] SC::Span<const char> view() const { return {storage.data(), used}; }
};

struct TlsManualEncryptedReadable : public SC::AsyncReadableStream
{
    SC::AsyncReadableStream::Request queue[4];

    bool probeReadBuffer    = false;
    bool acquiredReadBuffer = false;

    TlsManualEncryptedReadable() { setReadQueue(queue); }

    SC::Result emitEncrypted(SC::Span<const char> data)
    {
        SC::AsyncBufferView::ID bufferID;
        SC::Span<char>          buffer;
        SC_TRY(getBuffersPool().requestNewBuffer(data.sizeInBytes(), bufferID, buffer));
        SC_TRY(SC::Result::Explicit(buffer.sizeInBytes() >= data.sizeInBytes()));
        memcpy(buffer.data(), data.data(), data.sizeInBytes());
        getBuffersPool().setNewBufferSize(bufferID, data.sizeInBytes());
        eventData.emit(bufferID);
        getBuffersPool().unrefBuffer(bufferID);
        return SC::Result(true);
    }

  private:
    virtual SC::Result asyncRead() override
    {
        if (probeReadBuffer)
        {
            SC::AsyncBufferView::ID bufferID;
            SC::Span<char>          buffer;
            if (getBufferOrPause(1, bufferID, buffer))
            {
                acquiredReadBuffer = true;
                getBuffersPool().unrefBuffer(bufferID);
            }
        }
        return SC::Result(true);
    }
};

struct FixedTlsEncryptedWritable : public SC::AsyncWritableStream
{
    SC::AsyncWritableStream::Request queue[8];

    SC::Span<char> storage;
    SC::size_t     used       = 0;
    SC::size_t     readOffset = 0;
    bool           valid      = true;

    bool deferCompletion = false;

    SC::AsyncBufferView::ID pendingWrite;

    SC::Function<void(SC::AsyncBufferView::ID)> pendingCallback;

    FixedTlsEncryptedWritable() { setWriteQueue(queue); }

    SC::Result append(SC::Span<const char> data)
    {
        SC_TRY(SC::Result::Explicit(used + data.sizeInBytes() <= storage.sizeInBytes()));
        memcpy(storage.data() + used, data.data(), data.sizeInBytes());
        used += data.sizeInBytes();
        return SC::Result(true);
    }

    [[nodiscard]] SC::Span<const char> pending() const { return {storage.data() + readOffset, used - readOffset}; }

    void markPendingDelivered() { readOffset = used; }

    void completePendingWrite(SC::Result result = SC::Result(true))
    {
        const auto buffer = pendingWrite;
        pendingWrite      = {};
        auto callback     = SC::move(pendingCallback);
        getBuffersPool().unrefBuffer(buffer);
        finishedWriting(buffer, SC::move(callback), result);
    }

  private:
    virtual SC::Result asyncWrite(SC::AsyncBufferView::ID                     bufferID,
                                  SC::Function<void(SC::AsyncBufferView::ID)> cb) override
    {
        SC::Span<const char> data;
        SC::Result           result = getBuffersPool().getReadableData(bufferID, data);
        if (result)
        {
            result = append(data);
        }
        if (not result)
        {
            valid = false;
        }
        if (deferCompletion and result)
        {
            getBuffersPool().refBuffer(bufferID);
            pendingWrite    = bufferID;
            pendingCallback = SC::move(cb);
        }
        else
        {
            finishedWriting(bufferID, SC::move(cb), result);
        }
        return SC::Result(true);
    }
};

struct TlsHandshakePumpEvents
{
    SC::Result lastError = SC::Result(true);

    SC::size_t connected = 0;
    SC::size_t errors    = 0;

    void onConnected() { connected += 1; }
    void onError(SC::Result result)
    {
        if (not result)
        {
            errors += 1;
            lastError = result;
        }
    }
};

static SC::Result deliverPendingTlsHandshake(FixedTlsEncryptedWritable& source, TlsManualEncryptedReadable& target)
{
    SC::Span<const char> pending = source.pending();
    while (not pending.empty())
    {
        const SC::size_t     chunkSize = pending.sizeInBytes() < 4096 ? pending.sizeInBytes() : 4096;
        SC::Span<const char> chunk;
        SC_TRY(pending.sliceStartLength(0, chunkSize, chunk));
        SC_TRY(target.emitEncrypted(chunk));
        SC_TRY(pending.sliceStart(chunkSize, pending));
    }
    source.markPendingDelivered();
    return SC::Result(true);
}

template <SC::size_t SliceCount, SC::size_t SliceSize, SC::size_t DescriptorCount = SliceCount,
          typename Storage = char[SliceCount * SliceSize]>
struct TlsTestBufferPool
{
    SC::AsyncBufferView  buffers[DescriptorCount];
    Storage              memory;
    SC::AsyncBuffersPool pool;

    SC::Result init()
    {
        SC_TRY(SC::AsyncBuffersPool::sliceInEqualParts({buffers, SliceCount}, memory, SliceCount));
        pool.setBuffers(buffers);
        return SC::Result(true);
    }
};

#include "TlsTestSchannelAsync.h"

// The tests use one peer pair at a time. Keep only the large scratch buffers
// off the Windows stack, with fresh stream state for each test.
struct TlsTestEncryptedStreams
{
    struct Scratch
    {
        char inputMemory[12 * 4096];
        char outputMemory[65536];
    };

    static Scratch& scratch(bool server)
    {
        static Scratch peers[2];
        return peers[server ? 1 : 0];
    }

    TlsTestBufferPool<12, 4096, 16, SC::Span<char>> buffers;

    TlsManualEncryptedReadable input;
    FixedTlsEncryptedWritable  output;

    explicit TlsTestEncryptedStreams(bool server)
    {
        buffers.memory = scratch(server).inputMemory;
        output.storage = scratch(server).outputMemory;
    }

    SC::Result init()
    {
        SC_TRY(buffers.init());
        SC_TRY(input.init(buffers.pool));
        return output.init(buffers.pool);
    }
};

#if SC_PLATFORM_LINUX
static SC::Result expectAsyncKeyUpdate(bool gnuTLSServer, bool serverInitiates, bool deferWrites, bool abruptPeerEOF)
{
    using namespace SC;
    TlsBackendOptions clientBackendOptions;
    clientBackendOptions.backend        = gnuTLSServer ? TlsBackendKind::OpenSSL3 : TlsBackendKind::GnuTLS;
    clientBackendOptions.minimumVersion = TlsVersion::TLS13;
    TlsBackendOptions serverBackendOptions;
    serverBackendOptions.backend        = gnuTLSServer ? TlsBackendKind::GnuTLS : TlsBackendKind::OpenSSL3;
    serverBackendOptions.minimumVersion = TlsVersion::TLS13;
    serverBackendOptions.requireServer  = true;
    TlsBackend clientBackend;
    TlsBackend serverBackend;
    SC_TRY(clientBackend.init(clientBackendOptions));
    SC_TRY(serverBackend.init(serverBackendOptions));
    TlsTestEncryptedStreams clientStreams{false};
    TlsTestEncryptedStreams serverStreams{true};
    SC_TRY(clientStreams.init());
    SC_TRY(serverStreams.init());

    TlsAsyncTransportStorage<> clientQueues;
    TlsAsyncTransportStorage<> serverQueues;
    TlsAsyncTransport          client;
    TlsAsyncTransport          server;
    TlsAsyncTransportOptions   transportOptions;
    transportOptions.sendCloseNotifyOnWritableEnd = false;
    SC_TRY(client.init(clientBackend, clientStreams.input, clientStreams.output, clientStreams.buffers.pool,
                       clientQueues.queues(), transportOptions));
    SC_TRY(server.init(serverBackend, serverStreams.input, serverStreams.output, serverStreams.buffers.pool,
                       serverQueues.queues(), transportOptions));
    TlsHandshakePumpEvents events;
    client.onError.bind<TlsHandshakePumpEvents, &TlsHandshakePumpEvents::onError>(events);
    server.onError.bind<TlsHandshakePumpEvents, &TlsHandshakePumpEvents::onError>(events);
    client.onConnected.bind<TlsHandshakePumpEvents, &TlsHandshakePumpEvents::onConnected>(events);
    server.onConnected.bind<TlsHandshakePumpEvents, &TlsHandshakePumpEvents::onConnected>(events);
    const auto clientOptions = localhostClient(TlsVersion::TLS13, TlsVersion::TLS13);
    const auto serverOptions = localhostServer(TlsVersion::TLS13, TlsVersion::TLS13);
    const auto reclaimed     = [](AsyncBuffersPool& pool) -> Result
    {
        AsyncBufferView::ID held[16];
        size_t              count = 0;

        const auto release = MakeDeferred(
            [&]
            {
                while (count > 0)
                    pool.unrefBuffer(held[--count]);
            });
        Span<char> memory;
        while (count < 16 and pool.requestNewBuffer(4096, held[count], memory))
            count++;
        return Result::Explicit(count == 12);
    };
    const auto resetSlots = [&]() -> Result
    {
        clientStreams.output.deferCompletion = false;
        serverStreams.output.deferCompletion = false;
        clientStreams.input.destroy();
        serverStreams.input.destroy();
        clientStreams.output.destroy();
        serverStreams.output.destroy();
        SC_TRY(clientStreams.input.init(clientStreams.buffers.pool));
        SC_TRY(serverStreams.input.init(serverStreams.buffers.pool));
        SC_TRY(clientStreams.output.init(clientStreams.buffers.pool));
        SC_TRY(serverStreams.output.init(serverStreams.buffers.pool));
        SC_TRY(client.init(clientBackend, clientStreams.input, clientStreams.output, clientStreams.buffers.pool,
                           clientQueues.queues(), transportOptions));
        return server.init(serverBackend, serverStreams.input, serverStreams.output, serverStreams.buffers.pool,
                           serverQueues.queues(), transportOptions);
    };
    // Retire an in-flight handshake write before reusing any of its caller-owned storage.
    clientStreams.output.deferCompletion = true;
    SC_TRY(server.startServer(serverOptions));
    SC_TRY(client.startClient(clientOptions));
    SC_TRY(Result::Explicit(clientStreams.output.pendingWrite.isValid() and events.connected == 0));
    SC_TRY(client.close());
    SC_TRY(server.close());
    clientStreams.output.completePendingWrite();
    clientStreams.output.markPendingDelivered();
    serverStreams.output.markPendingDelivered();
    SC_TRY(Result::Explicit(events.errors == 0 and events.connected == 0));
    SC_TRY(reclaimed(clientStreams.buffers.pool));
    SC_TRY(reclaimed(serverStreams.buffers.pool));
    SC_TRY(resetSlots());
    SC_TRY(server.startServer(serverOptions));
    SC_TRY(client.startClient(clientOptions));
    for (unsigned step = 0; step < 32; ++step)
    {
        SC_TRY(deliverPendingTlsHandshake(clientStreams.output, serverStreams.input));
        SC_TRY(deliverPendingTlsHandshake(serverStreams.output, clientStreams.input));
    }
    SC_TRY(Result::Explicit(client.isConnected() and server.isConnected() and events.connected == 2));
    TlsAsyncTransport&          sender         = serverInitiates ? server : client;
    TlsAsyncTransport&          receiver       = serverInitiates ? client : server;
    FixedTlsEncryptedWritable&  senderOutput   = serverInitiates ? serverStreams.output : clientStreams.output;
    FixedTlsEncryptedWritable&  receiverOutput = serverInitiates ? clientStreams.output : serverStreams.output;
    TlsManualEncryptedReadable& senderInput    = serverInitiates ? serverStreams.input : clientStreams.input;
    TlsManualEncryptedReadable& receiverInput  = serverInitiates ? clientStreams.input : serverStreams.input;
    char                        receivedStorage[128];
    char                        repliedStorage[128];
    FixedTlsCollector           received;
    FixedTlsCollector           replied;
    received.stream  = &receiver.readable();
    received.storage = receivedStorage;
    replied.stream   = &sender.readable();
    replied.storage  = repliedStorage;
    SC_TRY(Result::Explicit(
        receiver.readable().eventData.addListener<FixedTlsCollector, &FixedTlsCollector::onData>(received)));
    SC_TRY(Result::Explicit(
        sender.readable().eventData.addListener<FixedTlsCollector, &FixedTlsCollector::onData>(replied)));
    SC_TRY(receiver.readable().start());
    SC_TRY(sender.readable().start());
    SC_TRY(sender.writable().write(AsyncBufferView(Span<const char>("before", 6))));
    SC_TRY(deliverPendingTlsHandshake(senderOutput, receiverInput));
    SC_TRY(Result::Explicit(bytesEqual(received.view(), {"before", 6})));
    SC_TRY(Result::Explicit(TlsTestHooks::requestKeyUpdate(sender.getConnection(), true)));
    senderOutput.deferCompletion = deferWrites;
    SC_TRY(sender.writable().write(AsyncBufferView(Span<const char>("after", 5))));
    SC_TRY(deliverPendingTlsHandshake(senderOutput, receiverInput));
    if (deferWrites)
    {
        SC_TRY(Result::Explicit(senderOutput.pendingWrite.isValid()));
        SC_TRY(sender.writable().write(AsyncBufferView(Span<const char>("queued", 6))));
        for (unsigned step = 0; step < 8 and senderOutput.pendingWrite.isValid(); ++step)
        {
            senderOutput.completePendingWrite();
            SC_TRY(deliverPendingTlsHandshake(senderOutput, receiverInput));
        }
        SC_TRY(Result::Explicit(not senderOutput.pendingWrite.isValid()));
    }
    const size_t pending = TlsTestHooks::pendingEncrypted(receiver.getConnection());
    if (pending != 0)
        ::printf("TLS13 async queued control bytes=%zu receiver=%u\n", pending,
                 static_cast<unsigned>(receiver.getConnection().getInfo().backend));
    SC_TRY(Result::Explicit(pending == 0));
    SC_TRY(deliverPendingTlsHandshake(receiverOutput, senderInput));
    receiverOutput.deferCompletion = deferWrites;
    SC_TRY(receiver.writable().write(AsyncBufferView(Span<const char>("reply", 5))));
    SC_TRY(deliverPendingTlsHandshake(receiverOutput, senderInput));
    if (deferWrites)
    {
        SC_TRY(Result::Explicit(receiverOutput.pendingWrite.isValid()));
        receiverOutput.completePendingWrite();
        SC_TRY(Result::Explicit(not receiverOutput.pendingWrite.isValid()));
    }
    const Span<const char> expected =
        deferWrites ? Span<const char>{"beforeafterqueued", 17} : Span<const char>{"beforeafter", 11};
    SC_TRY(Result::Explicit(received.valid and replied.valid and events.errors == 0 and
                            bytesEqual(received.view(), expected) and bytesEqual(replied.view(), {"reply", 5})));
    if (abruptPeerEOF)
    {
        receiverInput.eventEnd.emit();
        SC_TRY(Result::Explicit(
            events.errors == 1 and
            events.lastError.isError(TlsResultCategory,
                                     TlsError::AsyncDecryptStreamEncryptedStreamEndedWithoutCloseNotify)));
    }
    SC_TRY(client.close());
    SC_TRY(server.close());
    SC_TRY(reclaimed(clientStreams.buffers.pool));
    SC_TRY(reclaimed(serverStreams.buffers.pool));
    // Reuse the exact caller-owned slots only after old dispatch and deferred writes have retired.
    SC_TRY(resetSlots());
    SC_TRY(server.startServer(serverOptions));
    SC_TRY(client.startClient(clientOptions));
    for (unsigned step = 0; step < 32; ++step)
    {
        SC_TRY(deliverPendingTlsHandshake(clientStreams.output, serverStreams.input));
        SC_TRY(deliverPendingTlsHandshake(serverStreams.output, clientStreams.input));
    }
    SC_TRY(Result::Explicit(client.isConnected() and server.isConnected() and events.connected == 4 and
                            events.errors == (abruptPeerEOF ? 1u : 0u)));
    SC_TRY(client.close());
    SC_TRY(server.close());
    SC_TRY(reclaimed(clientStreams.buffers.pool));
    SC_TRY(reclaimed(serverStreams.buffers.pool));
    SC_TRY(clientBackend.close());
    return serverBackend.close();
}
#endif

enum class TlsShutdownScenario
{
    None,
    PeerFirst,
    Simultaneous,
    DelayedPeerFirst,
    PendingPeerFirst,
    Session,
    UnsupportedHalfClose,
    SessionOutputFailure,
    SessionBlockedInput,
    SessionReentrant,
    SessionClosePending,
    SessionCloseCallback,
};

static SC::Result requireTlsShutdownCondition(bool condition, const char* expression, int line)
{
    if (not condition)
        printf("TLS shutdown condition failed at line %d: %s\n", line, expression);
    return SC::Result::Explicit(condition);
}

#define SC_TLS_SHUTDOWN_CHECK(...) requireTlsShutdownCondition((__VA_ARGS__), #__VA_ARGS__, __LINE__)

static SC::Result checkDelayedTlsWriteClose(bool checkReceiveRecovery = false, bool checkInputRecovery = false,
                                            bool finishWrite = false, bool closeDuringFinish = false,
                                            TlsShutdownScenario shutdownScenario = TlsShutdownScenario::None,
                                            SC::TlsVersion      version          = SC::TlsVersion::TLS12,
                                            SC::TlsBackendKind  backendKind      = SC::TlsBackendKind::OpenSSL3)
{
    using namespace SC;
    TlsBackendOptions options;
    options.backend = backendKind;
    TlsBackend backend;
    SC_TRY(backend.init(options));

    TlsTestEncryptedStreams clientStreams{false};
    TlsTestEncryptedStreams serverStreams{true};
    SC_TRY(clientStreams.init());
    SC_TRY(serverStreams.init());

    TlsAsyncTransportStorage<> clientQueues;
    TlsAsyncTransportStorage<> serverQueues;
    TlsAsyncTransport          server;
    TlsAsyncTransportOptions   serverTransportOptions;

    const bool terminalClose = shutdownScenario == TlsShutdownScenario::Session or
                               shutdownScenario == TlsShutdownScenario::UnsupportedHalfClose or
                               shutdownScenario == TlsShutdownScenario::SessionOutputFailure or
                               shutdownScenario == TlsShutdownScenario::SessionBlockedInput or
                               shutdownScenario == TlsShutdownScenario::SessionReentrant or
                               shutdownScenario == TlsShutdownScenario::SessionClosePending or
                               shutdownScenario == TlsShutdownScenario::SessionCloseCallback;

    serverTransportOptions.sendCloseNotifyOnWritableEnd =
        not terminalClose and shutdownScenario != TlsShutdownScenario::Simultaneous;
    SC_TRY(server.init(backend, serverStreams.input, serverStreams.output, serverStreams.buffers.pool,
                       serverQueues.queues(), serverTransportOptions));
    auto serverOptions = localhostServer(version, version);
#if SC_PLATFORM_APPLE
    char   identity[4096];
    size_t identitySize = 0;
    if (backendKind == TlsBackendKind::SecureTransport)
    {
        SC_TRY(decodeBase64({TestPkcs12Base64, sizeof(TestPkcs12Base64) - 1}, identity, identitySize));
        serverOptions.certificate             = {};
        serverOptions.pkcs12Identity.data     = {identity, identitySize};
        serverOptions.pkcs12Identity.password = "test";
    }
#elif SC_PLATFORM_WINDOWS
    TlsTestBorrowedIdentity identity;
    if (backendKind == TlsBackendKind::Schannel)
    {
        SC_TRY(SC_TLS_SHUTDOWN_CHECK(identity.loadLeaf()));
        serverOptions.certificate              = {};
        serverOptions.schannelBorrowedIdentity = identity.identity;
    }
#endif
    SC_TRY(server.startServer(serverOptions));
    {
        TlsAsyncTransport        client;
        TlsAsyncTransportOptions transportOptions;
        transportOptions.sendCloseNotifyOnWritableEnd =
            not(closeDuringFinish or shutdownScenario != TlsShutdownScenario::None);
        SC_TRY(client.init(backend, clientStreams.input, clientStreams.output, clientStreams.buffers.pool,
                           clientQueues.queues(), transportOptions));
        auto clientOptions = localhostClient(version, version);
        if (backendKind == TlsBackendKind::SecureTransport or backendKind == TlsBackendKind::Schannel)
        {
            clientOptions.caCertificates = {};
            clientOptions.verifyMode     = TlsVerifyMode::InsecureNoVerify;
        }
        SC_TRY(client.startClient(clientOptions));
        for (int index = 0; index < 32 and not(client.isConnected() and server.isConnected()); ++index)
        {
            SC_TRY(deliverPendingTlsHandshake(clientStreams.output, serverStreams.input));
            SC_TRY(deliverPendingTlsHandshake(serverStreams.output, clientStreams.input));
        }
        SC_TRY(SC_TLS_SHUTDOWN_CHECK(client.isConnected() and server.isConnected()));
        if (terminalClose)
        {
            const char        payload[] = "Pending before peer alert";
            char              receivedStorage[64];
            FixedTlsCollector received;
            received.stream  = &server.readable();
            received.storage = receivedStorage;
            SC_TRY(SC_TLS_SHUTDOWN_CHECK(
                server.readable().eventData.addListener<FixedTlsCollector, &FixedTlsCollector::onData>(received)));
            SC_TRY(server.readable().start());
            char              incomingStorage[64];
            FixedTlsCollector incoming;
            incoming.stream  = &client.readable();
            incoming.storage = incomingStorage;
            struct Completion
            {
                int    completed = 0;
                bool   succeeded = false;
                Result result    = Result(true);

                TlsAsyncTransport* closeFromCallback = nullptr;

                Result closeResult = Result(true);
            } completion;
            if (shutdownScenario == TlsShutdownScenario::SessionCloseCallback)
                completion.closeFromCallback = &client;
            int&  completed = completion.completed;
            bool& succeeded = completion.succeeded;

            int errors = 0;

            client.onError = [&errors](Result) { ++errors; };

            Function<void(Result)> complete = [&completion](Result result)
            {
                ++completion.completed;
                completion.succeeded = static_cast<bool>(result);
                completion.result    = result;
                if (completion.closeFromCallback != nullptr)
                    completion.closeResult = completion.closeFromCallback->close();
            };
            struct ShutdownOnData
            {
                TlsAsyncTransport&      transport;
                Function<void(Result)>& complete;

                Span<const char> expected;

                int  calls = 0;
                bool valid = true;

                Result result = Result(true);

                void onData(AsyncBufferView::ID buffer)
                {
                    ++calls;
                    Span<const char> data;
                    valid = valid and transport.readable().getBuffersPool().getReadableData(buffer, data) and
                            bytesEqual(data, expected);
                    if (calls == 1)
                        result = transport.shutdownSession(move(complete));
                }
            } shutdownOnData = {client, complete, {payload, sizeof(payload) - 1}};

            auto checkFreshReuse = [&]() -> Result
            {
                SC_TRY(client.close());
                SC_TRY(server.close());
                SC_TRY(SC_TLS_SHUTDOWN_CHECK(not clientStreams.output.pendingWrite.isValid() and
                                             not serverStreams.output.pendingWrite.isValid()));
                (void)client.readable().eventData.removeAllListenersBoundTo(incoming);
                (void)client.readable().eventData.removeAllListenersBoundTo(shutdownOnData);
                (void)server.readable().eventData.removeAllListenersBoundTo(received);
                clientStreams.input.destroy();
                serverStreams.input.destroy();
                clientStreams.output.destroy();
                serverStreams.output.destroy();
                SC_TRY(clientStreams.input.init(clientStreams.buffers.pool));
                SC_TRY(serverStreams.input.init(serverStreams.buffers.pool));
                SC_TRY(clientStreams.output.init(clientStreams.buffers.pool));
                SC_TRY(serverStreams.output.init(serverStreams.buffers.pool));
                clientStreams.output.used       = 0;
                clientStreams.output.readOffset = 0;
                serverStreams.output.used       = 0;
                serverStreams.output.readOffset = 0;

                clientStreams.output.deferCompletion = false;
                serverStreams.output.deferCompletion = false;
                SC_TRY(client.init(backend, clientStreams.input, clientStreams.output, clientStreams.buffers.pool,
                                   clientQueues.queues(), transportOptions));
                SC_TRY(server.init(backend, serverStreams.input, serverStreams.output, serverStreams.buffers.pool,
                                   serverQueues.queues(), serverTransportOptions));
                SC_TRY(server.startServer(serverOptions));
                SC_TRY(client.startClient(clientOptions));
                for (int index = 0; index < 32 and not(client.isConnected() and server.isConnected()); ++index)
                {
                    SC_TRY(deliverPendingTlsHandshake(clientStreams.output, serverStreams.input));
                    SC_TRY(deliverPendingTlsHandshake(serverStreams.output, clientStreams.input));
                }
                SC_TRY(SC_TLS_SHUTDOWN_CHECK(client.isConnected() and server.isConnected()));
                SC_TRY(SC_TLS_SHUTDOWN_CHECK(not client.getConnection().hasReceivedCloseNotify() and
                                             not server.getConnection().hasReceivedCloseNotify()));
                received.used = incoming.used = 0;
                SC_TRY(SC_TLS_SHUTDOWN_CHECK(
                    server.readable().eventData.addListener<FixedTlsCollector, &FixedTlsCollector::onData>(received)));
                SC_TRY(SC_TLS_SHUTDOWN_CHECK(
                    client.readable().eventData.addListener<FixedTlsCollector, &FixedTlsCollector::onData>(incoming)));
                SC_TRY(server.readable().start());
                SC_TRY(client.readable().start());
                SC_TRY(client.writable().write(AsyncBufferView(Span<const char>(payload, sizeof(payload) - 1))));
                SC_TRY(deliverPendingTlsHandshake(clientStreams.output, serverStreams.input));
                SC_TRY(server.writable().write(AsyncBufferView(Span<const char>(payload, sizeof(payload) - 1))));
                SC_TRY(deliverPendingTlsHandshake(serverStreams.output, clientStreams.input));
                SC_TRY(SC_TLS_SHUTDOWN_CHECK(received.valid and incoming.valid and
                                             bytesEqual(received.view(), {payload, sizeof(payload) - 1}) and
                                             bytesEqual(incoming.view(), {payload, sizeof(payload) - 1})));
                SC_TRY(client.close());
                return server.close();
            };
            if (shutdownScenario == TlsShutdownScenario::UnsupportedHalfClose)
            {
                bool generated = true;
                SC_TRY(SC_TLS_SHUTDOWN_CHECK(client.getConnection().closeNotify(generated).isError(
                    TlsResultCategory, TlsError::ConnectionWriteHalfCloseUnsupported)));
                SC_TRY(SC_TLS_SHUTDOWN_CHECK(not generated and client.isConnected()));
                SC_TRY(SC_TLS_SHUTDOWN_CHECK(
                    client.shutdownWritable(move(complete))
                        .isError(TlsResultCategory, TlsError::ConnectionWriteHalfCloseUnsupported)));
                SC_TRY(SC_TLS_SHUTDOWN_CHECK(complete.isValid() and completed == 0 and client.isConnected()));
                SC_TRY(SC_TLS_SHUTDOWN_CHECK(not client.getConnection().hasSentCloseNotify()));
                SC_TRY(SC_TLS_SHUTDOWN_CHECK(not client.getConnection().hasReceivedCloseNotify()));
            }
            clientStreams.output.deferCompletion = true;
            SC_TRY(client.writable().write(AsyncBufferView(Span<const char>(payload, sizeof(payload) - 1))));
            SC_TRY(SC_TLS_SHUTDOWN_CHECK(clientStreams.output.pendingWrite.isValid()));
            if (shutdownScenario == TlsShutdownScenario::UnsupportedHalfClose)
            {
                // Rejection must leave both directions usable, including exact pending peer data.
                bool generated = true;
                SC_TRY(SC_TLS_SHUTDOWN_CHECK(server.getConnection().closeNotify(generated).isError(
                    TlsResultCategory, TlsError::ConnectionWriteHalfCloseUnsupported)));
                Function<void(Result)> rejected = [&completed](Result) { ++completed; };
                SC_TRY(SC_TLS_SHUTDOWN_CHECK(
                    server.shutdownWritable(move(rejected))
                        .isError(TlsResultCategory, TlsError::ConnectionWriteHalfCloseUnsupported)));
                SC_TRY(SC_TLS_SHUTDOWN_CHECK(not generated and completed == 0 and server.isConnected()));
                SC_TRY(SC_TLS_SHUTDOWN_CHECK(not server.getConnection().hasSentCloseNotify()));
                SC_TRY(SC_TLS_SHUTDOWN_CHECK(not server.getConnection().hasReceivedCloseNotify()));
                SC_TRY(deliverPendingTlsHandshake(clientStreams.output, serverStreams.input));
                SC_TRY(SC_TLS_SHUTDOWN_CHECK(received.valid and
                                             bytesEqual(received.view(), {payload, sizeof(payload) - 1})));
            }
            // Keep peer input in flight until after terminal close has deliberately disabled reads.
            SC_TRY(server.writable().write(AsyncBufferView(Span<const char>(payload, sizeof(payload) - 1))));
            AsyncBufferView::ID held[16];
            AsyncBufferView::ID queuedInput;

            bool ownsQueuedInput = false;

            size_t heldCount = 0;

            const auto releaseHeld = MakeDeferred(
                [&]
                {
                    if (ownsQueuedInput)
                        clientStreams.buffers.pool.unrefBuffer(queuedInput);
                    while (heldCount > 0)
                        clientStreams.buffers.pool.unrefBuffer(held[--heldCount]);
                });
            const bool blockInput = shutdownScenario == TlsShutdownScenario::SessionBlockedInput;
            if (blockInput)
            {
                SC_TRY(SC_TLS_SHUTDOWN_CHECK(
                    client.readable().eventData.addListener<FixedTlsCollector, &FixedTlsCollector::onData>(incoming)));
                SC_TRY(client.readable().start());
                Span<char> inputStorage;
                const auto encrypted = serverStreams.output.pending();
                SC_TRY(clientStreams.buffers.pool.requestNewBuffer(encrypted.sizeInBytes(), queuedInput, inputStorage));
                ownsQueuedInput = true;
                SC_TRY(SC_TLS_SHUTDOWN_CHECK(not encrypted.empty() and
                                             encrypted.sizeInBytes() <= inputStorage.sizeInBytes()));
                memcpy(inputStorage.data(), encrypted.data(), encrypted.sizeInBytes());
                clientStreams.buffers.pool.setNewBufferSize(queuedInput, encrypted.sizeInBytes());
                serverStreams.output.markPendingDelivered();
            }
            if (finishWrite or blockInput)
            {
                for (; heldCount < 16; ++heldCount)
                {
                    Span<char> unused;
                    if (not clientStreams.buffers.pool.requestNewBuffer(1, held[heldCount], unused))
                        break;
                }
                if (finishWrite)
                {
                    SC_TRY(client.writable().write(AsyncBufferView(Span<const char>(payload, sizeof(payload) - 1))));
                    client.writable().end();
                }
                if (blockInput)
                {
                    // The first record cannot decrypt without an output buffer. Queue a replay behind it:
                    // feeding that replay to TLS after terminal close would fail rather than silently pass.
                    clientStreams.input.eventData.emit(queuedInput);
                    clientStreams.input.eventData.emit(queuedInput);
                    clientStreams.buffers.pool.unrefBuffer(queuedInput);
                    ownsQueuedInput = false;
                    AsyncBufferView::ID unavailable;
                    Span<char>          unused;
                    const Result        available = clientStreams.buffers.pool.requestNewBuffer(1, unavailable, unused);
                    if (available)
                        clientStreams.buffers.pool.unrefBuffer(unavailable);
                    SC_TRY(SC_TLS_SHUTDOWN_CHECK(not available));
                    SC_TRY(SC_TLS_SHUTDOWN_CHECK(incoming.used == 0 and errors == 0));
                }
            }
            if (shutdownScenario == TlsShutdownScenario::SessionReentrant)
            {
                SC_TRY(SC_TLS_SHUTDOWN_CHECK(
                    client.readable().eventData.addListener<ShutdownOnData, &ShutdownOnData::onData>(shutdownOnData)));
                SC_TRY(client.readable().start());
                SC_TRY(deliverPendingTlsHandshake(serverStreams.output, clientStreams.input));
                SC_TRY(SC_TLS_SHUTDOWN_CHECK(shutdownOnData.calls == 1 and shutdownOnData.valid));
                SC_TRY(shutdownOnData.result);
                SC_TRY(server.writable().write(AsyncBufferView(Span<const char>(payload, sizeof(payload) - 1))));
            }
            else
                SC_TRY(client.shutdownSession(move(complete)));
            if (blockInput)
            {
                AsyncBufferView::ID reclaimed;
                Span<char>          unused;
                SC_TRY(clientStreams.buffers.pool.requestNewBuffer(1, reclaimed, unused));
                clientStreams.buffers.pool.unrefBuffer(reclaimed);
                SC_TRY(SC_TLS_SHUTDOWN_CHECK(reclaimed == queuedInput));
            }
            SC_TRY(SC_TLS_SHUTDOWN_CHECK(completed == 0));
            SC_TRY(SC_TLS_SHUTDOWN_CHECK(not client.restartWritable()));
            SC_TRY(SC_TLS_SHUTDOWN_CHECK(
                not client.writable().write(AsyncBufferView(Span<const char>(payload, sizeof(payload) - 1)))));
            Function<void(Result)> repeated = [&completed](Result) { ++completed; };
            SC_TRY(SC_TLS_SHUTDOWN_CHECK(not client.shutdownSession(move(repeated))));
            while (heldCount > 0)
                clientStreams.buffers.pool.unrefBuffer(held[--heldCount]);
            clientStreams.output.deferCompletion = false;
            if (shutdownScenario == TlsShutdownScenario::SessionClosePending)
            {
                SC_TRY(client.close());
                SC_TRY(SC_TLS_SHUTDOWN_CHECK(completed == 0));
                for (int index = 0; index < 8 and clientStreams.output.pendingWrite.isValid(); ++index)
                    clientStreams.output.completePendingWrite();
                clientStreams.output.eventFinish.emit();
                clientStreams.output.eventDrain.emit();
                SC_TRY(SC_TLS_SHUTDOWN_CHECK(completed == 0 and errors == 0));
                SC_TRY(checkFreshReuse());
                SC_TRY(SC_TLS_SHUTDOWN_CHECK(completed == 0));
                return backend.close();
            }
            if (shutdownScenario == TlsShutdownScenario::SessionOutputFailure)
            {
                SC_TRY(SC_TLS_SHUTDOWN_CHECK(clientStreams.output.pendingWrite.isValid()));
                clientStreams.output.completePendingWrite(
                    Result::Error(AsyncStreamsResultCategory, AsyncStreamsError::InvalidBufferID));
                // A pending shutdown owns its failure; it must not also notify the general error callback.
                SC_TRY(SC_TLS_SHUTDOWN_CHECK(completed == 1 and not succeeded and errors == 0));
                SC_TRY(SC_TLS_SHUTDOWN_CHECK(
                    completion.result.isError(AsyncStreamsResultCategory, AsyncStreamsError::InvalidBufferID)));
                for (int index = 0; index < 8 and clientStreams.output.pendingWrite.isValid(); ++index)
                    clientStreams.output.completePendingWrite();
                clientStreams.output.eventFinish.emit();
                clientStreams.output.eventDrain.emit();
                SC_TRY(SC_TLS_SHUTDOWN_CHECK(completed == 1 and not succeeded and errors == 0));
                SC_TRY(client.close());
                SC_TRY(checkFreshReuse());
                SC_TRY(SC_TLS_SHUTDOWN_CHECK(completed == 1));
                return backend.close();
            }
            for (int index = 0; index < 8 and clientStreams.output.pendingWrite.isValid(); ++index)
                clientStreams.output.completePendingWrite();
            SC_TRY(SC_TLS_SHUTDOWN_CHECK(completed == 1 and succeeded));
            if (shutdownScenario == TlsShutdownScenario::SessionCloseCallback)
            {
                SC_TRY(completion.closeResult);
                SC_TRY(SC_TLS_SHUTDOWN_CHECK(not client.isConnected() and errors == 0));
                clientStreams.output.eventFinish.emit();
                clientStreams.output.eventDrain.emit();
                SC_TRY(SC_TLS_SHUTDOWN_CHECK(completed == 1));
                SC_TRY(checkFreshReuse());
                SC_TRY(SC_TLS_SHUTDOWN_CHECK(completed == 1));
                return backend.close();
            }
            SC_TRY(SC_TLS_SHUTDOWN_CHECK(errors == 0));
            SC_TRY(SC_TLS_SHUTDOWN_CHECK(client.getConnection().getState() == TlsConnectionState::SessionClosed));
            SC_TRY(SC_TLS_SHUTDOWN_CHECK(not client.getConnection().hasReceivedCloseNotify()));
            if (blockInput)
            {
                client.readable().resumeReading();
                SC_TRY(SC_TLS_SHUTDOWN_CHECK(incoming.used == 0 and incoming.valid and errors == 0));
            }
            SC_TRY(deliverPendingTlsHandshake(serverStreams.output, clientStreams.input));
            SC_TRY(SC_TLS_SHUTDOWN_CHECK(not client.getConnection().hasReceivedCloseNotify()));
            if (shutdownScenario == TlsShutdownScenario::SessionReentrant)
                SC_TRY(SC_TLS_SHUTDOWN_CHECK(shutdownOnData.calls == 1 and shutdownOnData.valid and errors == 0));
            SC_TRY(deliverPendingTlsHandshake(clientStreams.output, serverStreams.input));
            SC_TRY(SC_TLS_SHUTDOWN_CHECK(received.valid));
            if (finishWrite)
            {
                SC_TRY(SC_TLS_SHUTDOWN_CHECK(received.used == 2 * (sizeof(payload) - 1)));
                SC_TRY(SC_TLS_SHUTDOWN_CHECK(memcmp(receivedStorage, payload, sizeof(payload) - 1) == 0));
                SC_TRY(SC_TLS_SHUTDOWN_CHECK(
                    memcmp(receivedStorage + sizeof(payload) - 1, payload, sizeof(payload) - 1) == 0));
            }
            else
                SC_TRY(SC_TLS_SHUTDOWN_CHECK(bytesEqual(received.view(), {payload, sizeof(payload) - 1})));
            SC_TRY(SC_TLS_SHUTDOWN_CHECK(server.getConnection().hasReceivedCloseNotify()));
            bool generated = false;
            SC_TRY(client.getConnection().closeSession(generated));
            SC_TRY(SC_TLS_SHUTDOWN_CHECK(generated and not client.getConnection().hasReceivedCloseNotify()));
            SC_TRY(checkFreshReuse());
            SC_TRY(SC_TLS_SHUTDOWN_CHECK(completed == 1));
            return backend.close();
        }
        if (shutdownScenario != TlsShutdownScenario::None)
        {
            const char        pendingPayload[] = "Pending before peer alert";
            char              plaintextStorage[64];
            FixedTlsCollector pendingReceived;
            pendingReceived.stream  = &server.readable();
            pendingReceived.storage = plaintextStorage;
            SC_TRY(SC_TLS_SHUTDOWN_CHECK(
                server.readable().eventData.addListener<FixedTlsCollector, &FixedTlsCollector::onData>(
                    pendingReceived)));
            SC_TRY(client.readable().start());
            SC_TRY(server.readable().start());
            if (shutdownScenario == TlsShutdownScenario::PendingPeerFirst)
            {
                clientStreams.output.deferCompletion = true;
                SC_TRY(client.writable().write(
                    AsyncBufferView(Span<const char>(pendingPayload, sizeof(pendingPayload) - 1))));
                SC_TRY(SC_TLS_SHUTDOWN_CHECK(clientStreams.output.pendingWrite.isValid()));
            }
            int  serverCompleted = 0;
            bool serverSucceeded = false;
            if (shutdownScenario == TlsShutdownScenario::Simultaneous)
            {
                Function<void(Result)> serverComplete = [&serverCompleted, &serverSucceeded](Result result)
                {
                    ++serverCompleted;
                    serverSucceeded = static_cast<bool>(result);
                };
                SC_TRY(server.shutdownWritable(move(serverComplete)));
                Function<void(Result)> serverRepeated = [&serverCompleted](Result) { ++serverCompleted; };
                SC_TRY(SC_TLS_SHUTDOWN_CHECK(not server.shutdownWritable(move(serverRepeated))));
            }
            else
            {
                server.writable().end();
                SC_TRY(deliverPendingTlsHandshake(serverStreams.output, clientStreams.input));
                SC_TRY(SC_TLS_SHUTDOWN_CHECK(client.getConnection().hasReceivedCloseNotify()));
            }
            if (shutdownScenario == TlsShutdownScenario::DelayedPeerFirst)
                clientStreams.output.deferCompletion = true;
            int                    completed = 0;
            bool                   succeeded = false;
            Function<void(Result)> complete  = [&completed, &succeeded](Result result)
            {
                ++completed;
                succeeded = static_cast<bool>(result);
            };
            SC_TRY(client.shutdownWritable(move(complete)));
            SC_TRY(SC_TLS_SHUTDOWN_CHECK(not client.restartWritable()));
            if (shutdownScenario == TlsShutdownScenario::DelayedPeerFirst or
                shutdownScenario == TlsShutdownScenario::PendingPeerFirst)
            {
                SC_TRY(SC_TLS_SHUTDOWN_CHECK(completed == 0 and clientStreams.output.pendingWrite.isValid()));
                Function<void(Result)> pendingRepeated = [&completed](Result) { ++completed; };
                SC_TRY(SC_TLS_SHUTDOWN_CHECK(not client.shutdownWritable(move(pendingRepeated))));
                clientStreams.output.deferCompletion = false;
                clientStreams.output.completePendingWrite();
            }
            SC_TRY(deliverPendingTlsHandshake(clientStreams.output, serverStreams.input));
            SC_TRY(deliverPendingTlsHandshake(serverStreams.output, clientStreams.input));
            SC_TRY(SC_TLS_SHUTDOWN_CHECK(completed == 1 and succeeded));
            SC_TRY(SC_TLS_SHUTDOWN_CHECK(client.getConnection().hasReceivedCloseNotify()));
            SC_TRY(SC_TLS_SHUTDOWN_CHECK(server.getConnection().hasReceivedCloseNotify()));
            if (shutdownScenario == TlsShutdownScenario::PendingPeerFirst)
            {
                if (not pendingReceived.valid or
                    not bytesEqual(pendingReceived.view(), {pendingPayload, sizeof(pendingPayload) - 1}))
                    printf("TLS pending shutdown backend=%u valid=%d received=%zu expected=%zu client=%u server=%u\n",
                           static_cast<unsigned>(backendKind), pendingReceived.valid,
                           pendingReceived.view().sizeInBytes(), sizeof(pendingPayload) - 1,
                           static_cast<unsigned>(client.getConnection().getState()),
                           static_cast<unsigned>(server.getConnection().getState()));
                SC_TRY(SC_TLS_SHUTDOWN_CHECK(
                    pendingReceived.valid and
                    bytesEqual(pendingReceived.view(), {pendingPayload, sizeof(pendingPayload) - 1})));
            }
            if (shutdownScenario == TlsShutdownScenario::Simultaneous)
                SC_TRY(SC_TLS_SHUTDOWN_CHECK(serverCompleted == 1 and serverSucceeded));
            Function<void(Result)> repeated = [&completed](Result) { ++completed; };
            SC_TRY(SC_TLS_SHUTDOWN_CHECK(not client.shutdownWritable(move(repeated))));
            SC_TRY(SC_TLS_SHUTDOWN_CHECK(completed == 1));
            SC_TRY(client.close());
            SC_TRY(client.init(backend, clientStreams.input, clientStreams.output, clientStreams.buffers.pool,
                               clientQueues.queues(), transportOptions));
            SC_TRY(client.close());
            SC_TRY(SC_TLS_SHUTDOWN_CHECK(completed == 1));
            SC_TRY(server.close());
            SC_TRY(backend.close());
            return Result(true);
        }
        char              plaintextMemory[64];
        FixedTlsCollector received;
        received.stream  = &client.readable();
        received.storage = plaintextMemory;
        if (checkReceiveRecovery or checkInputRecovery)
        {
            SC_TRY(SC_TLS_SHUTDOWN_CHECK(
                client.readable().eventData.addListener<FixedTlsCollector, &FixedTlsCollector::onData>(received)));
            SC_TRY(client.readable().start());
        }
        clientStreams.output.deferCompletion = true;
        const char plaintext[]               = "Delayed encrypted write";
        SC_TRY(client.writable().write(AsyncBufferView(Span<const char>(plaintext, sizeof(plaintext) - 1))));
        SC_TRY(SC_TLS_SHUTDOWN_CHECK(clientStreams.output.pendingWrite.isValid()));
        SC_TRY(SC_TLS_SHUTDOWN_CHECK(not clientStreams.output.pendingCallback.isValid()));
        if (closeDuringFinish)
        {
            struct CloseState
            {
                TlsAsyncTransport* transport;

                Result result = Result(true);

                bool called = false;
            };
            CloseState closeState = {&client};

            Function<void()> closeListener = [&closeState]
            {
                closeState.called = true;
                closeState.result = closeState.transport->close();
            };
            auto listenerCopy = closeListener;
            SC_TRY(SC_TLS_SHUTDOWN_CHECK(clientStreams.output.eventFinish.addListener(move(listenerCopy))));
            client.writable().end();
            bool shutdownNotified = false;

            Function<void(Result)> shutdownCallback = [&shutdownNotified](Result) { shutdownNotified = true; };
            SC_TRY(client.shutdownWritable(move(shutdownCallback)));
            for (int index = 0; index < 8 and clientStreams.output.pendingWrite.isValid(); ++index)
                clientStreams.output.completePendingWrite();
            SC_TRY(SC_TLS_SHUTDOWN_CHECK(closeState.called));
            SC_TRY(closeState.result);
            SC_TRY(SC_TLS_SHUTDOWN_CHECK(not shutdownNotified));
            SC_TRY(SC_TLS_SHUTDOWN_CHECK(clientStreams.output.eventFinish.removeListener(closeListener)));
        }
        if (checkReceiveRecovery or checkInputRecovery)
        {
            AsyncBufferView::ID held[16];
            AsyncBufferView::ID reservedInput;
            Span<char>          inputMemory;
            SC_TRY(clientStreams.buffers.pool.requestNewBuffer(4096, reservedInput, inputMemory));
            size_t heldCount   = 0;
            auto   releaseHeld = MakeDeferred(
                [&]
                {
                    if (reservedInput.isValid())
                        clientStreams.buffers.pool.unrefBuffer(reservedInput);
                    for (size_t index = 0; index < heldCount; ++index)
                        clientStreams.buffers.pool.unrefBuffer(held[index]);
                });
            for (; heldCount < 16; ++heldCount)
            {
                Span<char> unused;
                if (not clientStreams.buffers.pool.requestNewBuffer(1, held[heldCount], unused))
                    break;
            }
            const char incoming[] = "FULL DUPLEX";
            if (checkReceiveRecovery)
            {
                clientStreams.buffers.pool.unrefBuffer(reservedInput);
                reservedInput = {};
                SC_TRY(server.writable().write(AsyncBufferView(Span<const char>(incoming, sizeof(incoming) - 1))));
                SC_TRY(deliverPendingTlsHandshake(serverStreams.output, clientStreams.input));
                SC_TRY(SC_TLS_SHUTDOWN_CHECK(received.view().empty()));
            }
            else
            {
                clientStreams.input.probeReadBuffer = true;
                clientStreams.input.pause();
                clientStreams.input.resumeReading();
                SC_TRY(SC_TLS_SHUTDOWN_CHECK(not clientStreams.input.acquiredReadBuffer));
            }
            if (finishWrite)
                clientStreams.output.end();
            clientStreams.output.completePendingWrite();
            if (checkReceiveRecovery)
            {
                SC_TRY((received.valid and bytesEqual(received.view(), {incoming, sizeof(incoming) - 1}))
                           ? Result(true)
                           : Result::Error(ResultCategory(0x80000000u), 2));
            }
            else
            {
                SC_TRY(SC_TLS_SHUTDOWN_CHECK(clientStreams.input.acquiredReadBuffer));
            }
        }
        SC_TRY(client.close());
        // Reusing transport state must not restore a callback from the previous TLS session.
        SC_TRY(client.init(backend, clientStreams.input, clientStreams.output, clientStreams.buffers.pool,
                           clientQueues.queues()));
        SC_TRY(client.close());
    }
    if (clientStreams.output.pendingWrite.isValid())
        clientStreams.output.completePendingWrite();
    SC_TRY(server.close());
    SC_TRY(backend.close());
    return Result(true);
}

#undef SC_TLS_SHUTDOWN_CHECK

#if SC_PLATFORM_WINDOWS
#define SC_TLS_TEST_NO_INLINE __declspec(noinline)
#else
#define SC_TLS_TEST_NO_INLINE __attribute__((noinline))
#endif

template <typename Callback>
static SC_TLS_TEST_NO_INLINE void runTlsTestSection(Callback callback)
{
    callback();
}

#if defined(SC_TEST_TLS_NETWORK_FRAMEWORK)
#include "../../../Extra/Experimental/TlsNetworkFramework/Tests/TlsNetworkFrameworkTestIntegration.inl"
#endif

struct SC::TlsTest : public SC::TestCase
{
#if SC_PLATFORM_WINDOWS || SC_PLATFORM_APPLE || SC_PLATFORM_LINUX
    static constexpr bool HasPlatformBackend = true;
#else
    static constexpr bool HasPlatformBackend = false;
#endif

    void closeMemoryConnections(TlsConnection& client, TlsConnection& server)
    {
        SC_TEST_EXPECT(client.close());
        SC_TEST_EXPECT(server.close());
    }

    template <typename Callback>
    SC_TLS_TEST_NO_INLINE void withTlsBackends(const TlsBackendOptions& clientOptions,
                                               const TlsBackendOptions& serverOptions, Callback callback)
    {
        TlsBackend   clientBackend;
        TlsBackend   serverBackend;
        const Result clientReady = clientBackend.init(clientOptions);
        const Result serverReady = serverBackend.init(serverOptions);
        if (clientReady and serverReady)
        {
            callback(clientBackend, serverBackend);
            SC_TEST_EXPECT(clientBackend.close());
            SC_TEST_EXPECT(serverBackend.close());
            return;
        }

        SC_TEST_EXPECT(not clientBackend.isInitialized() or not serverBackend.isInitialized());
        if (clientBackend.isInitialized())
            SC_TEST_EXPECT(clientBackend.close());
        if (serverBackend.isInitialized())
            SC_TEST_EXPECT(serverBackend.close());
    }

    template <typename Callback>
    void withMemoryConnections(const TlsBackendOptions& clientOptions, const TlsBackendOptions& serverOptions,
                               Callback callback)
    {
        withTlsBackends(clientOptions, serverOptions,
                        [&](TlsBackend& clientBackend, TlsBackend& serverBackend)
                        {
                            TlsConnection client;
                            TlsConnection server;
                            SC_TEST_EXPECT(client.init(clientBackend));
                            SC_TEST_EXPECT(server.init(serverBackend));
                            // The test closes its connections while its borrowed options and buffers are still alive.
                            callback(client, server, clientBackend, serverBackend);
                        });
    }

    void checkMutualTls(TlsBackendKind serverProvider, bool presentClientIdentity)
    {
        withMemoryConnections({TlsBackendKind::OpenSSL3}, {serverProvider},
                              [&](TlsConnection& client, TlsConnection& server, TlsBackend&, TlsBackend&)
                              {
                                  const bool gnuTLSServer      = serverProvider == TlsBackendKind::GnuTLS;
                                  StringSpan clientProtocols[] = {"h2", "http/1.1"};
                                  StringSpan serverProtocols[] = {"http/1.1", "h2"};

                                  TlsClientOptions clientOptions;
                                  clientOptions.serverName     = "localhost";
                                  clientOptions.verifyMode     = TlsVerifyMode::VerifyPeer;
                                  clientOptions.caCertificates = LocalhostIdentity.pemCertificateChain;
                                  if (presentClientIdentity)
                                      clientOptions.certificate = ApiLocalhostIdentity;

                                  TlsServerOptions serverOptions;
                                  serverOptions.certificate    = LocalhostIdentity;
                                  serverOptions.verifyMode     = TlsVerifyMode::VerifyPeer;
                                  serverOptions.caCertificates = ApiLocalhostIdentity.pemCertificateChain;
                                  if (gnuTLSServer and presentClientIdentity)
                                  {
                                      clientOptions.alpnProtocols = clientProtocols;
                                      serverOptions.alpnProtocols = serverProtocols;
                                  }

                                  SC_TEST_EXPECT(server.startServer(serverOptions));
                                  SC_TEST_EXPECT(client.startClient(clientOptions));

                                  char         encryptedStorage[16384];
                                  const Result handshake = completeMemoryBIOHandshake(client, server, encryptedStorage);
                                  if (presentClientIdentity)
                                  {
                                      SC_TEST_EXPECT(handshake);
                                      SC_TEST_EXPECT(client.getState() == TlsConnectionState::Connected);
                                      SC_TEST_EXPECT(server.getState() == TlsConnectionState::Connected);
                                      if (gnuTLSServer)
                                      {
                                          SC_TEST_EXPECT(server.getInfo().negotiatedVersion != TlsVersion::Unknown);
                                          SC_TEST_EXPECT(not server.getInfo().negotiatedProtocol.isEmpty());
                                          SC_TEST_EXPECT(not server.getInfo().cipherName.isEmpty());
                                          SC_TEST_EXPECT(server.getInfo().applicationProtocol == "http/1.1");
                                      }
                                  }
                                  else
                                  {
                                      SC_TEST_EXPECT(not handshake);
                                      SC_TEST_EXPECT(
                                          server.getState() == TlsConnectionState::Error or
                                          (not gnuTLSServer and client.getState() == TlsConnectionState::Error));
                                  }
                                  closeMemoryConnections(client, server);
                              });
    }

    SC_TLS_TEST_NO_INLINE void checkNativeClientOptions(TlsBackendKind provider)
    {
        TlsBackend backend;
        if (not backend.init(TlsBackendOptions{provider}))
        {
            SC_TEST_EXPECT(not backend.isInitialized());
            return;
        }

        const bool       schannel = provider == TlsBackendKind::Schannel;
        TlsClientOptions defaults;
        defaults.serverName = "example.com";
        defaults.verifyMode = TlsVerifyMode::InsecureNoVerify;
        const auto check    = [&](const TlsClientOptions& options, TlsError error, bool expectErrorState = false)
        {
            SC_TEST_EXPECT(
                expectClientStartMessage(backend, options, Result::Error(TlsResultCategory, error), expectErrorState));
        };

        TlsClientOptions options = defaults;
        if (schannel)
        {
            options.caCertificates = LocalhostIdentity.pemCertificateChain;
            check(options, TlsError::ConnectionSchannelCustomCACertificatesAreNotImplementedYet);
        }
        else
        {
            options            = {};
            options.verifyMode = TlsVerifyMode::VerifyPeer;
            check(options, TlsError::ConnectionSecureTransportVerifiedClientRequiresServerName, true);

            options                    = defaults;
            options.caCertificatesPath = "/tmp/test-ca.pem";
            check(options, TlsError::ConnectionSecureTransportCAFilePathsAreNotImplementedYet);

            options                = defaults;
            options.verifyMode     = TlsVerifyMode::VerifyPeer;
            options.caCertificates = {"invalid CA", 10};
            check(options, TlsError::ConnectionSecureTransportCACertificateImportFailed, true);
        }

        options                                 = defaults;
        options.certificate.pemCertificateChain = LocalhostIdentity.pemCertificateChain;
        check(options, schannel ? TlsError::ConnectionSchannelClientCertificatesAreNotImplementedYet
                                : TlsError::ConnectionSecureTransportClientCertificatesAreNotImplementedYet);

        StringSpan protocols[] = {"http/1.1"};
        options                = defaults;
        options.alpnProtocols  = protocols;
        check(options, schannel ? TlsError::ConnectionSchannelALPNNotImplementedYet
                                : TlsError::ConnectionSecureTransportALPNNotImplementedYet);

        struct VersionCase
        {
            TlsVersion TlsClientOptions::* field;
            TlsError                       schannelError;
            TlsError                       secureTransportError;
        };
        const VersionCase versions[] = {
            {&TlsClientOptions::minimumVersion, TlsError::ConnectionSchannelMinimumTLSVersionNotSupported,
             TlsError::ConnectionSecureTransportMinimumTLSVersionNotSupported},
            {&TlsClientOptions::maximumVersion, TlsError::ConnectionSchannelMaximumTLSVersionNotSupported,
             TlsError::ConnectionSecureTransportMaximumTLSVersionNotSupported},
        };
        for (const auto& test : versions)
        {
            options             = defaults;
            options.*test.field = TlsVersion::TLS13;
            if (schannel and backend.getCapabilities().supportsTLS13 and options.minimumVersion == TlsVersion::TLS13)
                continue; // An omitted maximum selects the requested version.
            check(options, schannel ? test.schannelError : test.secureTransportError);
        }

        SC_TEST_EXPECT(backend.close());
    }

    SC_TLS_TEST_NO_INLINE void checkClientPumpStarts(TlsBackendKind provider)
    {
        TlsBackend   backend;
        const Result backendResult   = backend.init(TlsBackendOptions{provider});
        const bool   secureTransport = provider == TlsBackendKind::SecureTransport;
        if (not backendResult)
        {
            SC_TEST_EXPECT(not backend.isInitialized());
            if (secureTransport)
                SC_TEST_EXPECT(backendResult.errorValue() != 0);
            return;
        }

        if (secureTransport)
        {
            SC_TEST_EXPECT(backend.isInitialized());
            SC_TEST_EXPECT(backend.getKind() == TlsBackendKind::SecureTransport);
            SC_TEST_EXPECT(backend.getInfo().backendName == "SecureTransport");
        }

        TlsConnection connection;
        SC_TEST_EXPECT(connection.init(backend));
        TlsClientOptions options;
        options.verifyMode = TlsVerifyMode::InsecureNoVerify;
        if (secureTransport)
            options.maximumVersion = TlsVersion::TLS12;
        else
            options.serverName = "example.com";

        SC_TEST_EXPECT(connection.startClient(options));
        SC_TEST_EXPECT(connection.getState() == TlsConnectionState::Handshaking or
                       connection.getState() == TlsConnectionState::Connected);
        char   encrypted[4096];
        size_t produced = 0;
        SC_TEST_EXPECT(connection.produceEncrypted(encrypted, produced));
        SC_TEST_EXPECT(produced > 0);

        size_t consumed = secureTransport ? 0 : 123;
        SC_TEST_EXPECT(connection.consumeEncrypted({}, consumed));
        SC_TEST_EXPECT(consumed == 0);

        SC_TEST_EXPECT(connection.close());
        SC_TEST_EXPECT(backend.close());
    }

    SC_TLS_TEST_NO_INLINE void checkVerifiedClientRequiresServerName(TlsBackendKind provider)
    {
        TlsBackend backend;
        if (not backend.init(TlsBackendOptions{provider}))
        {
            SC_TEST_EXPECT(not backend.isInitialized());
            return;
        }

        TlsConnection connection;
        SC_TEST_EXPECT(connection.init(backend));
        TlsClientOptions options;
        options.verifyMode = TlsVerifyMode::VerifyPeer;
        const auto result  = connection.startClient(options);
        if (provider == TlsBackendKind::Schannel)
            SC_TEST_EXPECT(
                result.isError(TlsResultCategory, TlsError::ConnectionSchannelVerifiedClientRequiresServerName));
        else
            SC_TEST_EXPECT(not result);
        SC_TEST_EXPECT(connection.getState() == TlsConnectionState::Error);
        SC_TEST_EXPECT(connection.close());
        SC_TEST_EXPECT(backend.close());
    }

    void checkOpenSSLAsyncTransport()
    {
        withTlsBackends(
            {TlsBackendKind::OpenSSL3}, {TlsBackendKind::OpenSSL3},
            [&](TlsBackend& clientBackend, TlsBackend& serverBackend)
            {
                TlsTestEncryptedStreams clientStreams{false};
                TlsTestEncryptedStreams serverStreams{true};
                SC_TEST_EXPECT(clientStreams.init());
                SC_TEST_EXPECT(serverStreams.init());

                TlsAsyncTransportStorage<> clientQueues;
                TlsAsyncTransportStorage<> serverQueues;
                TlsHandshakePumpEvents     clientEvents;
                TlsHandshakePumpEvents     serverEvents;
                TlsAsyncTransport          clientTransport;
                TlsAsyncTransport          serverTransport;

                clientTransport.onConnected.bind<TlsHandshakePumpEvents, &TlsHandshakePumpEvents::onConnected>(
                    clientEvents);
                serverTransport.onConnected.bind<TlsHandshakePumpEvents, &TlsHandshakePumpEvents::onConnected>(
                    serverEvents);
                clientTransport.onError.bind<TlsHandshakePumpEvents, &TlsHandshakePumpEvents::onError>(clientEvents);
                serverTransport.onError.bind<TlsHandshakePumpEvents, &TlsHandshakePumpEvents::onError>(serverEvents);
                SC_TEST_EXPECT(clientTransport.init(clientBackend, clientStreams.input, clientStreams.output,
                                                    clientStreams.buffers.pool, clientQueues.queues()));
                SC_TEST_EXPECT(serverTransport.init(serverBackend, serverStreams.input, serverStreams.output,
                                                    serverStreams.buffers.pool, serverQueues.queues()));

                const auto clientOptions =
                    localhostClient(TlsVersion::TLS12, TlsVersion::TLS12, TlsVerifyMode::VerifyPeer);
                const auto serverOptions = localhostServer(TlsVersion::TLS12, TlsVersion::TLS12);
                SC_TEST_EXPECT(serverTransport.startServer(serverOptions));
                SC_TEST_EXPECT(clientTransport.startClient(clientOptions));

                for (int step = 0; step < 32; ++step)
                {
                    SC_TEST_EXPECT(deliverPendingTlsHandshake(clientStreams.output, serverStreams.input));
                    SC_TEST_EXPECT(deliverPendingTlsHandshake(serverStreams.output, clientStreams.input));
                    if (clientTransport.isConnected() and serverTransport.isConnected())
                        break;
                }

                SC_TEST_EXPECT(clientTransport.isConnected());
                SC_TEST_EXPECT(serverTransport.isConnected());
                SC_TEST_EXPECT(clientEvents.connected == 1);
                SC_TEST_EXPECT(clientEvents.errors == 0);
                SC_TEST_EXPECT(serverEvents.connected == 1);
                SC_TEST_EXPECT(serverEvents.errors == 0);

                char              serverPlaintextStorage[64];
                char              clientPlaintextStorage[64];
                FixedTlsCollector serverPlaintext;
                FixedTlsCollector clientPlaintext;
                serverPlaintext.stream  = &serverTransport.readable();
                serverPlaintext.storage = {serverPlaintextStorage, sizeof(serverPlaintextStorage)};
                SC_TEST_EXPECT(
                    (serverTransport.readable().eventData.addListener<FixedTlsCollector, &FixedTlsCollector::onData>(
                        serverPlaintext)));
                SC_TEST_EXPECT(serverTransport.readable().start());

                const char clientMessage[] = "TRANSPORT";
                SC_TEST_EXPECT(clientTransport.writable().write(
                    AsyncBufferView(SC::Span<const char>(clientMessage, sizeof(clientMessage) - 1))));
                SC_TEST_EXPECT(deliverPendingTlsHandshake(clientStreams.output, serverStreams.input));
                SC_TEST_EXPECT(serverPlaintext.valid);
                SC_TEST_EXPECT(bytesEqual(serverPlaintext.view(), {clientMessage, sizeof(clientMessage) - 1}));

                clientPlaintext.stream  = &clientTransport.readable();
                clientPlaintext.storage = {clientPlaintextStorage, sizeof(clientPlaintextStorage)};
                SC_TEST_EXPECT(
                    (clientTransport.readable().eventData.addListener<FixedTlsCollector, &FixedTlsCollector::onData>(
                        clientPlaintext)));
                SC_TEST_EXPECT(clientTransport.readable().start());

                const char serverMessage[] = "ADAPTER";
                SC_TEST_EXPECT(serverTransport.writable().write(
                    AsyncBufferView(SC::Span<const char>(serverMessage, sizeof(serverMessage) - 1))));
                SC_TEST_EXPECT(deliverPendingTlsHandshake(serverStreams.output, clientStreams.input));
                SC_TEST_EXPECT(clientPlaintext.valid);
                SC_TEST_EXPECT(bytesEqual(clientPlaintext.view(), {serverMessage, sizeof(serverMessage) - 1}));

                serverTransport.writable().end();
                SC_TEST_EXPECT(serverTransport.getConnection().hasSentCloseNotify());
                SC_TEST_EXPECT(deliverPendingTlsHandshake(serverStreams.output, clientStreams.input));
                SC_TEST_EXPECT(clientTransport.getConnection().hasReceivedCloseNotify());
                clientStreams.input.eventError.emit(SC::Result(false));
                SC_TEST_EXPECT(clientEvents.errors == 0);
                clientStreams.output.eventError.emit(SC::Result(false));
                SC_TEST_EXPECT(clientEvents.errors == 1);
                SC_TEST_EXPECT(clientTransport.close());
                SC_TEST_EXPECT(serverTransport.close());
            });
    }

    TlsTest(SC::TestReport& report) : TestCase(report, "TlsTest")
    {
#if SC_PLATFORM_WINDOWS && SC_TLS_ENABLE_TEST_HOOKS
        if (test_section("inspect PEM trial journal", Execute::OnlyExplicit))
        {
            PortableTrialIdentity fixture;
            SC_TEST_EXPECT(fixture.load(report, LocalhostIdentity.pemPrivateKey));
            SC_TEST_EXPECT(inspectTrialJournal(fixture.pem));
        }
        if (test_section("PEM trial journal restart", Execute::OnlyExplicit))
        {
            PortableTrialIdentity fixture;
            SC_TEST_EXPECT(fixture.load(report, LocalhostIdentity.pemPrivateKey));
            SC_TEST_EXPECT(checkTrialJournal(report, fixture.pem, ApiLocalhostIdentity, false));
            SC_TEST_EXPECT(checkTrialJournal(report, fixture.pem, ApiLocalhostIdentity, true));
        }
        if (test_section("Schannel unnamed policy before PEM import", Execute::OnlyExplicit))
        {
            SC::TlsServerCredentials credentials;
            SC::TlsServerOptions     options;
            SC::TlsProvisionReport   outcome;
            PortableTrialIdentity    fixture;
            SC_TEST_EXPECT(fixture.load(report, LocalhostIdentity.pemPrivateKey));
            const auto result = SC::TlsTestHooks::checkSchannelPolicyOrder(credentials, fixture.pem, outcome);
            SC_TEST_EXPECT(
                resultEquals(result, SC::Result::Error(SC::TlsResultCategory, SC::TlsError::ServerProvisionLookup)));
            SC_TEST_EXPECT(resultEquals(result, outcome.primary) and outcome.cleanup);
            SC_TEST_EXPECT(outcome.disposition == SC::TlsProvisionDisposition::CreatedUnverified);
            SC_TEST_EXPECT(outcome.phase == SC::TlsProvisionPhase::VerifyCreated);
            SC_TEST_EXPECT(not options.setIdentity(credentials));
        }
        if (test_section("Schannel managed PEM binding before lookup"))
        {
            using namespace SC;
            TlsServerCredentials credentials;
            TlsServerOptions     options;
            TlsProvisionReport   outcome;
            TlsProvisionBinding  binding;
            unsigned char        fingerprint[32];
            SC_TEST_EXPECT(TlsTestHooks::schannelLeafFingerprint(LocalhostIdentity, fingerprint));
            const TlsPersistence policies[] = {TlsPersistence::ExistingOnly, TlsPersistence::AllowIfRequired};
            for (auto policy : policies)
            {
                TlsProvisionOptions provision;
                provision.persistence = policy;
                provision.name        = "Fixture.v1";
                provision.binding     = &binding;
                provision.report      = &outcome;
                const auto reject     = [&]
                {
                    SC_TEST_EXPECT(credentials
                                       .provision(LocalhostIdentity.pemCertificateChain,
                                                  LocalhostIdentity.pemPrivateKey, provision)
                                       .isError(TlsResultCategory, TlsError::ServerProvisionPending));
                    SC_TEST_EXPECT(outcome.phase == TlsProvisionPhase::Reconcile and outcome.cleanup);
                    SC_TEST_EXPECT(outcome.disposition == TlsProvisionDisposition::NoWrite);
                    SC_TEST_EXPECT(not options.setIdentity(credentials));
                    TlsTestHooks::NamedKeyScript script;
                    script.binding     = &binding;
                    script.persistence = policy;
                    script.found       = true;
                    SC_TEST_EXPECT(not TlsTestHooks::checkSchannelPem(credentials, LocalhostIdentity, script, outcome));
                    SC_TEST_EXPECT(script.opens == 0 and script.creates == 0);
                };
                binding = {};
                reject();
                binding.name       = "Fixture.v1";
                binding.leafSha256 = {fingerprint, 31};
                reject();
                binding.leafSha256 = fingerprint;
                fingerprint[31] ^= 1;
                reject();
                fingerprint[31] ^= 1;
                binding.name = "fixture.v1";
                reject();
                binding.name = "Fixture.v1";
                TlsTestHooks::NamedKeyScript missing;
                missing.persistence = policy;
                missing.binding     = &binding;
                missing.absent      = true;
                SC_TEST_EXPECT(not TlsTestHooks::checkSchannelPem(credentials, LocalhostIdentity, missing, outcome));
                SC_TEST_EXPECT(missing.opens == 1 and missing.creates == 0 and missing.intents == 0);
                SC_TEST_EXPECT(outcome.phase == TlsProvisionPhase::Lookup and outcome.cleanup);
                SC_TEST_EXPECT(not options.setIdentity(credentials));
            }
        }
        if (test_section("Schannel PEM before named lookup"))
        {
            SC::TlsServerCredentials credentials;
            SC::TlsServerOptions     options;

            const auto check = [&](SC::TlsCertificateChain pem, SC::TlsError expected, bool reachesLookup)
            {
                SC::TlsTestHooks::NamedKeyScript script;
                SC::TlsProvisionReport           outcome;
                const auto result = SC::TlsTestHooks::checkSchannelPem(credentials, pem, script, outcome);
                return resultEquals(result, SC::Result::Error(SC::TlsResultCategory, expected)) and
                       resultEquals(result, outcome.primary) and outcome.cleanup and
                       script.opens == (reachesLookup ? 1u : 0u) and script.closes == 0 and
                       outcome.disposition == SC::TlsProvisionDisposition::NoWrite and
                       not options.setIdentity(credentials);
            };
            auto input                = LocalhostIdentity;
            input.pemCertificateChain = {"bad", 3};
            SC_TEST_EXPECT(check(input, SC::TlsError::ServerProvisionCertificate, false));
            char             chain[sizeof(TestCertificate) * 2];
            constexpr size_t length = sizeof(TestCertificate) - 1;
            memcpy(chain, TestCertificate, length);
            memcpy(chain + length, TestCertificate, length);
            input.pemCertificateChain = {chain, length * 2};
            SC_TEST_EXPECT(check(input, SC::TlsError::ServerProvisionCertificate, false));
            constexpr char invalid[] = "-----BEGIN CERTIFICATE-----\nAAB=\n-----END CERTIFICATE-----\n";
            memcpy(chain + length, invalid, sizeof(invalid) - 1);
            input.pemCertificateChain = {chain, length + sizeof(invalid) - 1};
            SC_TEST_EXPECT(check(input, SC::TlsError::ServerProvisionCertificate, false));
            input               = LocalhostIdentity;
            input.pemPrivateKey = {"bad", 3};
            SC_TEST_EXPECT(check(input, SC::TlsError::ServerProvisionKey, false));
            input.pemPrivateKey = ApiLocalhostIdentity.pemPrivateKey;
            SC_TEST_EXPECT(check(input, SC::TlsError::ConnectionSchannelBorrowedIdentityMismatch, false));
            SC_TEST_EXPECT(check(LocalhostIdentity, SC::TlsError::ServerProvisionLookup, true));
        }
        if (test_section("Schannel PEM simulated creation recovery"))
        {
            using Phase       = SC::TlsProvisionPhase;
            using Disposition = SC::TlsProvisionDisposition;
            using Journal     = SC::TlsTestHooks::NamedKeyScript::Journal;
            SC::TlsTestHooks::NamedKeyScript script;
            SC::TlsProvisionReport           outcome;
            SC::TlsServerCredentials         credentials;
            SC::TlsServerOptions             options;

            const auto attempt = [&]()
            { return SC::TlsTestHooks::checkSchannelPem(credentials, LocalhostIdentity, script, outcome); };
            const auto reset = [&]()
            {
                script             = {};
                script.persistence = SC::TlsPersistence::AllowIfRequired;
                script.absent      = true;
            };
            // Neither ambiguous lookup nor confirmed absence in ExistingOnly permits a write.
            script.absent = true;
            SC_TEST_EXPECT(not attempt());
            SC_TEST_EXPECT(script.intents == 0 and script.creates == 0);
            reset();
            script.absent = false;
            SC_TEST_EXPECT(not attempt());
            SC_TEST_EXPECT(script.intents == 0 and script.creates == 0);
            reset();
            script.failure = Phase::RecordIntent;
            SC_TEST_EXPECT(not attempt());
            SC_TEST_EXPECT(script.intents == 1 and script.creates == 0 and outcome.disposition == Disposition::NoWrite);

            const Phase failures[] = {Phase::Create,   Phase::Restrict,      Phase::Import,
                                      Phase::Finalize, Phase::VerifyCreated, Phase::RecordCompletion};
            for (auto failure : failures)
            {
                reset();
                script.failure = failure;
                SC_TEST_EXPECT(not attempt());
                SC_TEST_EXPECT(outcome.phase == failure and not outcome.primary and outcome.cleanup);
                SC_TEST_EXPECT(script.journal == Journal::Pending and script.intents == 1 and script.creates == 1);
                SC_TEST_EXPECT(not options.setIdentity(credentials));
                const auto expected = failure == Phase::RecordCompletion ? Disposition::VerifiedCreation
                                      : failure == Phase::VerifyCreated  ? Disposition::CreatedUnverified
                                                                         : Disposition::PossiblePersistence;
                SC_TEST_EXPECT(outcome.disposition == expected);
                SC_TEST_EXPECT(script.closes == (failure == Phase::Create ? 0u : script.found ? 2u : 1u));

                // A fresh attempt must consult pending intent before even opening a matching key.
                SC::TlsTestHooks::NamedKeyScript restart;
                restart.journal = script.journal;
                restart.found   = true;
                SC::TlsServerCredentials fresh;
                SC::TlsProvisionReport   retry;
                SC_TEST_EXPECT(not SC::TlsTestHooks::checkSchannelPem(fresh, LocalhostIdentity, restart, retry));
                SC_TEST_EXPECT(retry.phase == Phase::Reconcile and restart.opens == 0 and restart.creates == 0);
                SC_TEST_EXPECT(not options.setIdentity(fresh));
                SC_TEST_EXPECT(outcome.phase == failure);
                restart.persistence = SC::TlsPersistence::AllowIfRequired;
                SC_TEST_EXPECT(not SC::TlsTestHooks::checkSchannelPem(fresh, LocalhostIdentity, restart, retry));
                SC_TEST_EXPECT(retry.phase == Phase::Reconcile and restart.opens == 0 and restart.intents == 0);
            }
            for (unsigned read = 1; read <= 3; ++read)
            {
                reset();
                script.invalidPolicyRead = read;
                SC_TEST_EXPECT(not attempt());
                SC_TEST_EXPECT(script.blobs == (read == 1 ? 0u : 1u));
                SC_TEST_EXPECT(script.finalizations == (read == 3 ? 1u : 0u));
                SC_TEST_EXPECT(script.closes == 1 and script.journal == Journal::Pending and
                               not options.setIdentity(credentials));
            }
            reset();
            script.released = false;
            SC_TEST_EXPECT(not attempt());
            SC_TEST_EXPECT(outcome.primary and not outcome.cleanup and script.journal == Journal::Pending);
            SC_TEST_EXPECT(script.opens == 1 and script.closes == 1 and script.completions == 0);
            SC_TEST_EXPECT(not options.setIdentity(credentials));
            reset();
            SC_TEST_EXPECT(attempt());
            SC_TEST_EXPECT(outcome.phase == Phase::Ready and outcome.disposition == Disposition::VerifiedCreation);
            SC_TEST_EXPECT(script.journal == Journal::Completed and script.opens == 2 and script.closes == 2);
            SC_TEST_EXPECT(options.setIdentity(credentials));
            options = {};
            SC_TEST_EXPECT(credentials.close());
            SC_TEST_EXPECT(attempt());
            SC_TEST_EXPECT(outcome.disposition == Disposition::VerifiedReuse);
            SC_TEST_EXPECT(script.creates == 1 and script.completions == 1 and script.closes == 3);
            SC_TEST_EXPECT(credentials.close());

            reset();
            script.journal = Journal::Unavailable;
            SC_TEST_EXPECT(not attempt());
            SC_TEST_EXPECT(script.opens == 0 and script.intents == 0 and script.creates == 0);
            script.journal = Journal::Corrupt;
            SC_TEST_EXPECT(not attempt());
            SC_TEST_EXPECT(script.opens == 0 and script.intents == 0 and script.creates == 0);

            const auto unpublished = [&]()
            {
                return not attempt() and script.journal == Journal::Pending and script.creates == 1 and
                       not options.setIdentity(credentials);
            };
            reset();
            script.originalMatched = false;
            SC_TEST_EXPECT(unpublished());
            SC_TEST_EXPECT(script.opens == 1 and script.closes == 1 and
                           outcome.disposition == Disposition::CreatedUnverified);
            reset();
            script.missingOnReopen = true;
            SC_TEST_EXPECT(unpublished());
            SC_TEST_EXPECT(script.opens == 2 and script.closes == 1);
            reset();
            script.matched = false;
            SC_TEST_EXPECT(unpublished());
            SC_TEST_EXPECT(script.opens == 2 and script.closes == 2 and script.completions == 0);
            reset();
            script.failSecondClose = true;
            SC_TEST_EXPECT(unpublished());
            SC_TEST_EXPECT(not outcome.cleanup and script.closes == 2 and script.completions == 0);
            reset();
            script.failProviderRelease = true;
            SC_TEST_EXPECT(unpublished());
            SC_TEST_EXPECT(not outcome.cleanup and script.closes == 2 and script.completions == 0);
            reset();
            script.staleCompletion = true;
            SC_TEST_EXPECT(unpublished());
            SC_TEST_EXPECT(outcome.phase == Phase::RecordCompletion and script.completions == 1);

            reset();
            script.failure            = Phase::RecordIntent;
            script.loseAcknowledgment = true;
            SC_TEST_EXPECT(not attempt());
            SC_TEST_EXPECT(script.journal == Journal::Pending and script.creates == 0);
            SC_TEST_EXPECT(not attempt());
            SC_TEST_EXPECT(outcome.phase == Phase::Reconcile and script.intents == 1 and script.opens == 1);

            reset();
            script.failure            = Phase::RecordCompletion;
            script.loseAcknowledgment = true;
            SC_TEST_EXPECT(not attempt());
            SC_TEST_EXPECT(outcome.phase == Phase::RecordCompletion and script.journal == Journal::Completed);
            SC_TEST_EXPECT(not options.setIdentity(credentials));
            const auto durable = script.journal;
            reset();
            script.journal = durable;
            SC_TEST_EXPECT(not attempt());
            SC_TEST_EXPECT(script.intents == 0 and script.creates == 0);
            script.found = true;
            SC_TEST_EXPECT(attempt());
            SC_TEST_EXPECT(outcome.disposition == Disposition::VerifiedReuse and script.creates == 0);
            SC_TEST_EXPECT(credentials.close());
        }
        if (test_section("Schannel PEM simulated named key"))
        {
            SC::TlsServerCredentials         credentials;
            SC::TlsServerOptions             options;
            SC::TlsProvisionReport           outcome;
            SC::TlsTestHooks::NamedKeyScript script;
            const auto                       attempt = [&]()
            {
                script.found = true;
                return SC::TlsTestHooks::checkSchannelPem(credentials, LocalhostIdentity, script, outcome);
            };
            const auto rejected = [&]()
            {
                const auto result = attempt();
                return resultEquals(result,
                                    SC::Result::Error(SC::TlsResultCategory, SC::TlsError::ServerProvisionPolicy)) and
                       outcome.phase == SC::TlsProvisionPhase::VerifyExisting and outcome.cleanup and
                       script.opens == 1 and script.closes == 1 and not options.setIdentity(credentials);
            };
            script.readable = false;
            SC_TEST_EXPECT(rejected());
            script         = {};
            script.machine = true;
            SC_TEST_EXPECT(rejected());
            script            = {};
            script.exportable = true;
            SC_TEST_EXPECT(rejected());
            script            = {};
            script.extraUsage = true;
            SC_TEST_EXPECT(rejected());

            script          = {};
            script.matched  = false;
            script.released = false;
            SC_TEST_EXPECT(
                resultEquals(attempt(), SC::Result::Error(SC::TlsResultCategory,
                                                          SC::TlsError::ConnectionSchannelBorrowedIdentityMismatch)));
            SC_TEST_EXPECT(not outcome.primary and not outcome.cleanup and script.closes == 1);
            SC_TEST_EXPECT(not options.setIdentity(credentials));
            script          = {};
            script.released = false;
            SC_TEST_EXPECT(not attempt());
            SC_TEST_EXPECT(outcome.primary and not outcome.cleanup and script.closes == 1);
            SC_TEST_EXPECT(outcome.disposition == SC::TlsProvisionDisposition::VerifiedReuse);
            SC_TEST_EXPECT(not options.setIdentity(credentials));
            for (int i = 0; i < 2; ++i)
            {
                script = {};
                SC_TEST_EXPECT(attempt());
                SC_TEST_EXPECT(outcome.phase == SC::TlsProvisionPhase::Ready);
                SC_TEST_EXPECT(outcome.disposition == SC::TlsProvisionDisposition::VerifiedReuse);
                SC_TEST_EXPECT(options.setIdentity(credentials));
                SC_TEST_EXPECT(options.schannelBorrowedIdentity.keyName == "Fixture.v1");
                SC_TEST_EXPECT(not options.schannelBorrowedIdentity.leafCertificateDer.empty());
                SC_TEST_EXPECT(options.certificate.pemPrivateKey.empty());
                options = {};
                SC_TEST_EXPECT(credentials.close());
                SC_TEST_EXPECT(credentials.close());
                SC_TEST_EXPECT(script.opens == 1 and script.closes == 1);
                SC_TEST_EXPECT(strcmp(outcome.name, "Fixture.v1") == 0);
            }
        }
#endif
#if defined(SC_TLS_ENABLE_MANAGED_PEM) && SC_TLS_ENABLE_MANAGED_PEM
        if (test_section("managed PEM startup admission"))
        {
            runTlsTestSection(
                [&]()
                {
                    TlsManagedPem          operation;
                    TlsManagedPem::Outcome outcome;
                    TlsServerCredentials   credentials;
                    TlsServerOptions       options;
                    TlsCertificateChain    pem;
                    pem.pemCertificateChain = {"chain", 5};
                    pem.pemPrivateKey       = {"key", 3};
#if SC_PLATFORM_WINDOWS
                    SC_TEST_EXPECT(not operation.prepare(credentials, pem, TlsBackendKind::Auto, outcome));
                    SC_TEST_EXPECT(outcome.report.primary ==
                                   Result::Error(TlsResultCategory, TlsError::ServerProvisionPending));
                    operation.name      = "Server.Test";
                    operation.admission = TlsManagedPem::Admission::EnrollOnce;
                    operation.attempt   = "00000000000000000000000000000000";
                    SC_TEST_EXPECT(not operation.prepare(credentials, pem, TlsBackendKind::Schannel, outcome));
                    SC_TEST_EXPECT(outcome.report.primary ==
                                   Result::Error(TlsResultCategory, TlsError::ServerProvisionOptionsInvalid));
                    SC_TEST_EXPECT(outcome.journalClosed and
                                   outcome.report.disposition == TlsProvisionDisposition::NoWrite);
                    SC_TEST_EXPECT(not options.setIdentity(credentials));
#endif
#if SC_PLATFORM_WINDOWS || SC_PLATFORM_LINUX || SC_PLATFORM_APPLE
                    operation.admission = TlsManagedPem::Admission::EnrollOnce;
                    SC_TEST_EXPECT(operation.prepare(credentials, pem, TlsBackendKind::OpenSSL3, outcome));
                    SC_TEST_EXPECT(outcome.report.disposition == TlsProvisionDisposition::NoWrite);
                    SC_TEST_EXPECT(not operation.prepare(credentials, pem, TlsBackendKind::Auto, outcome));
                    SC_TEST_EXPECT(outcome.report.primary ==
                                   Result::Error(TlsResultCategory, TlsError::ServerCredentialsBusy));
                    SC_TEST_EXPECT(options.setIdentity(credentials));
                    SC_TEST_EXPECT(options.certificate.pemPrivateKey.data() == pem.pemPrivateKey.data());
                    options = {};
                    SC_TEST_EXPECT(credentials.close());
#else
                    SC_TEST_EXPECT(not operation.prepare(credentials, pem, TlsBackendKind::OpenSSL3, outcome));
                    SC_TEST_EXPECT(outcome.report.primary ==
                                   Result::Error(TlsResultCategory, TlsError::ServerProvisionUnsupported));
                    SC_TEST_EXPECT(outcome.report.disposition == TlsProvisionDisposition::NoWrite);
                    SC_TEST_EXPECT(not options.setIdentity(credentials));
#endif
                });
        }
#endif
        if (test_section("server version selection across fragmented ClientHello records"))
        {
            using Offer = TlsClientHello::Offer;
            // Split the handshake header itself. The vector offers GREASE,
            // TLS 1.2 and TLS 1.3, in that order.
            unsigned char  records[] = {22,   3, 1, 0, 2, 1,  0, 22, 3, 3, 0, 56,   0,    54, 3, 3, 0,
                                        0,    0, 0, 0, 0, 0,  0, 0,  0, 0, 0, 0,    0,    0,  0, 0, 0,
                                        0,    0, 0, 0, 0, 0,  0, 0,  0, 0, 0, 0,    0,    0,  0, 0, 2,
                                        0x13, 1, 1, 0, 0, 11, 0, 43, 0, 7, 6, 0xaa, 0xaa, 3,  3, 3, 4};
            const auto*    bytes     = reinterpret_cast<const char*>(records);
            char           scratch[64];
            TlsClientHello reader = {};
            for (size_t size = 0; size < sizeof(records); ++size)
                SC_TEST_EXPECT(reader.feed({bytes, size}, scratch) == Offer::Incomplete);
            const Span<const char> input{bytes, sizeof(records)};
            SC_TEST_EXPECT(reader.feed(input, scratch) == Offer::TLS13);
            SC_TEST_EXPECT(TlsClientHello{}.feed(input, {scratch, 40}) == Offer::Invalid);
            records[sizeof(records) - 1] = 2;
            SC_TEST_EXPECT(TlsClientHello{}.feed(input, scratch) == Offer::TLS12);
            records[sizeof(records) - 3] = 1;
            SC_TEST_EXPECT(TlsClientHello{}.feed(input, scratch) == Offer::Invalid);
            records[sizeof(records) - 7] = 4;
            SC_TEST_EXPECT(TlsClientHello{}.feed(input, scratch) == Offer::Invalid);
            records[sizeof(records) - 10] = 44;
            SC_TEST_EXPECT(TlsClientHello{}.feed(input, scratch) == Offer::TLS12);
            records[0] = 23;
            SC_TEST_EXPECT(TlsClientHello{}.feed(input, scratch) == Offer::Invalid);
        }

        if (test_section("portable server provisioning"))
        {
            SC::TlsServerCredentials first;
            SC::TlsServerOptions     options;
            SC::TlsServerIdentity    archive;
            archive.pkcs12 = {"archive", 7};
            SC_TEST_EXPECT(options.setIdentity(archive));
            SC_TEST_EXPECT(not options.setIdentity(first));
            SC_TEST_EXPECT(options.pkcs12Identity.data.data() == archive.pkcs12.data());
            const SC::Span<const char> chain{"chain", 5};
            const SC::Span<const char> key{"key", 3};
            SC::TlsProvisionOptions    policy;
            SC::TlsProvisionReport     outcome;
            policy.report  = &outcome;
            policy.backend = TlsBackendKind::None;
            SC_TEST_EXPECT(not first.provision(chain, key, policy));
#if SC_PLATFORM_WINDOWS || SC_PLATFORM_LINUX || SC_PLATFORM_APPLE
            policy.backend = TlsBackendKind::OpenSSL3;
            SC_TEST_EXPECT(first.provision(chain, key, policy));
            SC_TEST_EXPECT(outcome.disposition == TlsProvisionDisposition::NoWrite and outcome.provider.isEmpty());
            SC_TEST_EXPECT(options.setIdentity(first));
            SC_TEST_EXPECT(options.certificate.pemPrivateKey.data() == key.data());
            SC_TEST_EXPECT(options.setIdentity(archive));
            SC_TEST_EXPECT(first.close());
#endif
            policy.backend = TlsBackendKind::Auto;
            SC_TEST_EXPECT(not first.provision({}, key));
            SC_TEST_EXPECT(not first.provision(chain, {}));
            policy.name = "Server.v1";
            SC_TEST_EXPECT(not first.provision(chain, key, policy));
            SC_TEST_EXPECT(not outcome.primary and outcome.cleanup and outcome.phase == SC::TlsProvisionPhase::Input);
            policy.persistence = static_cast<SC::TlsPersistence>(255);
            SC_TEST_EXPECT(not first.provision(chain, key, policy));
            policy.persistence             = SC::TlsPersistence::AllowIfRequired;
            const SC::StringSpan invalid[] = {"", "-bad", "a/b", "a\\b", "a\0b", "a b"};
            for (auto name : invalid)
            {
                policy.name = name;
                SC_TEST_EXPECT(not first.provision(chain, key, policy));
            }
            policy.name = "Server.v1";
#if SC_PLATFORM_APPLE || SC_PLATFORM_LINUX
            SC_TEST_EXPECT(first.provision(chain, key));
            SC_TEST_EXPECT(not first.provision(chain, key, policy));
            SC_TEST_EXPECT(options.setIdentity(first));
            SC_TEST_EXPECT(options.pkcs12Identity.data.empty());
            SC_TEST_EXPECT(options.certificate.pemPrivateKey.data() == key.data());
            SC::TlsServerCredentials second;
            SC_TEST_EXPECT(second.provision({"next", 4}, key, policy));
            SC_TEST_EXPECT(outcome.phase == SC::TlsProvisionPhase::Ready and outcome.primary and outcome.cleanup);
            SC_TEST_EXPECT(outcome.disposition == SC::TlsProvisionDisposition::NoWrite);
            SC_TEST_EXPECT(strcmp(outcome.name, "Server.v1") == 0 and outcome.provider.isEmpty());
            SC_TEST_EXPECT(options.setIdentity(second));
            SC_TEST_EXPECT(first.close());
            SC_TEST_EXPECT(options.certificate.pemCertificateChain.sizeInBytes() == 4);
            SC_TEST_EXPECT(options.setIdentity(archive));
            SC_TEST_EXPECT(second.close());
            policy.persistence = SC::TlsPersistence::ExistingOnly;
            SC_TEST_EXPECT(first.provision(chain, key, policy));
#else
            SC_TEST_EXPECT(not first.provision(chain, key));
            SC_TEST_EXPECT(not first.provision(chain, key, policy));
#endif
            SC_TEST_EXPECT(first.close());
            SC_TEST_EXPECT(first.close());
            SC_TEST_EXPECT(not options.setIdentity(first));
            SC_TEST_EXPECT(options.pkcs12Identity.data.data() == archive.pkcs12.data());
        }
        if (test_section("portable server identity configuration"))
        {
            SC::TlsServerOptions  options;
            SC::TlsServerIdentity source;
            SC_TEST_EXPECT(not options.setIdentity(source));
            source.certificate = {"cert", 4};
            SC_TEST_EXPECT(not options.setIdentity(source));
            source.privateKey = {"key", 3};
            SC_TEST_EXPECT(options.setIdentity(source));
            SC_TEST_EXPECT(options.certificate.pemPrivateKey.data() == source.privateKey.data());
            source.keyName = "named";
            SC_TEST_EXPECT(not options.setIdentity(source));
            SC_TEST_EXPECT(options.certificate.pemPrivateKey.data() == source.privateKey.data());
            source.privateKey = {};
            SC::Span<const char> chain[1];
            source.intermediates = chain;
            SC_TEST_EXPECT(not options.setIdentity(source));
            chain[0] = {"issuer", 6};
            SC_TEST_EXPECT(options.setIdentity(source));
            SC_TEST_EXPECT(options.schannelBorrowedIdentity.intermediateCertificatesDer.data() == chain);
            SC_TEST_EXPECT(options.certificate.pemPrivateKey.empty());
            source.pkcs12 = {"archive", 7};
            SC_TEST_EXPECT(not options.setIdentity(source));
            source          = {};
            source.pkcs12   = {"archive", 7};
            source.password = "pass";
            SC_TEST_EXPECT(options.setIdentity(source));
            SC_TEST_EXPECT(options.pkcs12Identity.data.data() == source.pkcs12.data());
            SC_TEST_EXPECT(options.schannelBorrowedIdentity.keyName.isEmpty());
            source.pkcs12      = {};
            source.certificate = {"cert", 4};
            source.privateKey  = {"key", 3};
            SC_TEST_EXPECT(not options.setIdentity(source));
        }
#if defined(SC_TEST_TLS_NETWORK_FRAMEWORK)
#include "../../../Extra/Experimental/TlsNetworkFramework/Tests/TlsNetworkFrameworkTestSections.inl"
#endif
#if SC_PLATFORM_APPLE || SC_PLATFORM_WINDOWS
        if (test_section("native automatic half-close rejection is atomic"))
        {
            runTlsTestSection(
                [&]
                {
                    TlsBackendOptions options;
#if SC_PLATFORM_APPLE
                    options.backend = TlsBackendKind::SecureTransport;
#else
                    options.backend = TlsBackendKind::Schannel;
#endif
                    TlsBackend backend;
                    SC_TEST_EXPECT(backend.init(options));
                    TlsTestBufferPool<4, 1024> buffers;
                    SC_TEST_EXPECT(buffers.init());
                    auto&                      pool = buffers.pool;
                    TlsManualEncryptedReadable input;
                    FixedTlsEncryptedWritable  output;
                    SC_TEST_EXPECT(input.init(pool));
                    SC_TEST_EXPECT(output.init(pool));
                    TlsAsyncTransportStorage<> queues;
                    TlsAsyncTransport          transport;
                    SC_TEST_EXPECT(transport.init(backend, input, output, pool, queues.queues())
                                       .isError(TlsResultCategory, TlsError::ConnectionWriteHalfCloseUnsupported));
                    SC_TEST_EXPECT(transport.getConnection().getInfo().backend == TlsBackendKind::None);
                    TlsAsyncTransportOptions explicitClose;
                    explicitClose.sendCloseNotifyOnWritableEnd = false;
                    SC_TEST_EXPECT(transport.init(backend, input, output, pool, queues.queues(), explicitClose));
                    SC_TEST_EXPECT(transport.init(backend, input, output, pool, queues.queues())
                                       .isError(TlsResultCategory, TlsError::ConnectionWriteHalfCloseUnsupported));
                    SC_TEST_EXPECT(transport.getConnection().getInfo().backend == options.backend);
                    SC_TEST_EXPECT(not backend.close());
                    TlsAsyncEncryptStream        encrypt;
                    AsyncReadableStream::Request readQueue[2];
                    AsyncWritableStream::Request writeQueue[2];
                    SC_TEST_EXPECT(encrypt.init(pool, transport.getConnection(), readQueue, writeQueue)
                                       .isError(TlsResultCategory, TlsError::ConnectionWriteHalfCloseUnsupported));
                    SC_TEST_EXPECT(encrypt.init(pool, transport.getConnection(), readQueue, writeQueue, false));
                    SC_TEST_EXPECT(encrypt.setSendCloseNotifyOnEnd(true).isError(
                        TlsResultCategory, TlsError::ConnectionWriteHalfCloseUnsupported));
                    SC_TEST_EXPECT(not encrypt.getSendCloseNotifyOnEnd());
                    SC_TEST_EXPECT(encrypt.setSendCloseNotifyOnEnd(true, static_cast<TlsCloseMode>(255))
                                       .isError(TlsResultCategory, TlsError::ConnectionCloseModeInvalid));
                    SC_TEST_EXPECT(not encrypt.getSendCloseNotifyOnEnd());
                    encrypt.AsyncReadableStream::destroy();
                    encrypt.AsyncWritableStream::destroy();
                    SC_TEST_EXPECT(transport.close());
                    SC_TEST_EXPECT(backend.close());
                });
        }

        if (test_section("native terminal close and unsupported half-close", Execute::OnlyExplicit))
        {
            runTlsTestSection(
                [&]
                {
                    bool available = false;
                    SC_TEST_EXPECT(expectNativeTlsServerAvailability(available));
                    if (not available)
                        return;
#if SC_PLATFORM_APPLE
                    const auto backend = TlsBackendKind::SecureTransport;
#else
                    const auto backend = TlsBackendKind::Schannel;
#endif
                    for (auto scenario :
                         {TlsShutdownScenario::Session, TlsShutdownScenario::UnsupportedHalfClose,
                          TlsShutdownScenario::SessionOutputFailure, TlsShutdownScenario::SessionBlockedInput,
                          TlsShutdownScenario::SessionReentrant, TlsShutdownScenario::SessionClosePending,
                          TlsShutdownScenario::SessionCloseCallback})
                        SC_TEST_EXPECT(checkDelayedTlsWriteClose(false, false, false, false, scenario,
                                                                 TlsVersion::TLS12, backend));
                    SC_TEST_EXPECT(checkDelayedTlsWriteClose(false, false, true, false, TlsShutdownScenario::Session,
                                                             TlsVersion::TLS12, backend));
                });
        }
#endif

        if (test_section("terminal close output failure completes once", Execute::OnlyExplicit))
        {
            runTlsTestSection(
                [&]
                {
                    for (TlsVersion version : {TlsVersion::TLS12, TlsVersion::TLS13})
                        SC_TEST_EXPECT(checkDelayedTlsWriteClose(false, false, false, false,
                                                                 TlsShutdownScenario::SessionOutputFailure, version));
                });
        }

        if (test_section("terminal close reentrancy and pending teardown", Execute::OnlyExplicit))
        {
            runTlsTestSection(
                [&]
                {
                    for (TlsVersion version : {TlsVersion::TLS12, TlsVersion::TLS13})
                        for (auto scenario :
                             {TlsShutdownScenario::SessionReentrant, TlsShutdownScenario::SessionClosePending,
                              TlsShutdownScenario::SessionCloseCallback})
                            SC_TEST_EXPECT(checkDelayedTlsWriteClose(false, false, false, false, scenario, version));
                });
        }

        if (test_section("terminal close retires queued decrypt", Execute::OnlyExplicit))
        {
            runTlsTestSection(
                [&]
                {
                    for (TlsVersion version : {TlsVersion::TLS12, TlsVersion::TLS13})
                        SC_TEST_EXPECT(checkDelayedTlsWriteClose(false, false, false, false,
                                                                 TlsShutdownScenario::SessionBlockedInput, version));
                });
        }

        if (test_section("terminal close preserves pending writes", Execute::OnlyExplicit))
        {
            runTlsTestSection(
                [&]
                {
                    for (TlsVersion version : {TlsVersion::TLS12, TlsVersion::TLS13})
                    {
                        SC_TEST_EXPECT(checkDelayedTlsWriteClose(false, false, false, false,
                                                                 TlsShutdownScenario::Session, version));
                        SC_TEST_EXPECT(checkDelayedTlsWriteClose(false, false, true, false,
                                                                 TlsShutdownScenario::Session, version));
                    }
                });
        }

#if SC_PLATFORM_LINUX
        if (test_section("GnuTLS shutdown contract", Execute::OnlyExplicit))
        {
            runTlsTestSection(
                [&]
                {
                    for (TlsVersion version : {TlsVersion::TLS12, TlsVersion::TLS13})
                    {
                        for (auto scenario :
                             {TlsShutdownScenario::Session, TlsShutdownScenario::SessionOutputFailure,
                              TlsShutdownScenario::SessionBlockedInput, TlsShutdownScenario::SessionReentrant,
                              TlsShutdownScenario::SessionClosePending, TlsShutdownScenario::SessionCloseCallback,
                              TlsShutdownScenario::PeerFirst, TlsShutdownScenario::Simultaneous,
                              TlsShutdownScenario::DelayedPeerFirst, TlsShutdownScenario::PendingPeerFirst})
                            SC_TEST_EXPECT(checkDelayedTlsWriteClose(false, false, false, false, scenario, version,
                                                                     TlsBackendKind::GnuTLS));
                        SC_TEST_EXPECT(checkDelayedTlsWriteClose(
                            false, false, true, false, TlsShutdownScenario::Session, version, TlsBackendKind::GnuTLS));
                    }
                });
        }
#endif

        if (test_section("peer-first close notify permits reciprocal shutdown", Execute::OnlyExplicit))
        {
            runTlsTestSection(
                [&]
                {
                    for (TlsVersion version : {TlsVersion::TLS12, TlsVersion::TLS13})
                    {
                        SC_TEST_EXPECT(checkDelayedTlsWriteClose(false, false, false, false,
                                                                 TlsShutdownScenario::PeerFirst, version));
                        SC_TEST_EXPECT(checkDelayedTlsWriteClose(false, false, false, false,
                                                                 TlsShutdownScenario::Simultaneous, version));
                        SC_TEST_EXPECT(checkDelayedTlsWriteClose(false, false, false, false,
                                                                 TlsShutdownScenario::DelayedPeerFirst, version));
                        SC_TEST_EXPECT(checkDelayedTlsWriteClose(false, false, false, false,
                                                                 TlsShutdownScenario::PendingPeerFirst, version));
                    }
                });
        }

        if (test_section("delayed encrypted write cannot borrow a closed transport", Execute::OnlyExplicit))
        {
            runTlsTestSection([&] { SC_TEST_EXPECT(checkDelayedTlsWriteClose()); });
        }

        if (test_section("shared pool recovers receive after delayed encrypted write", Execute::OnlyExplicit))
        {
            runTlsTestSection([&] { SC_TEST_EXPECT(checkDelayedTlsWriteClose(true)); });
        }

        if (test_section("shared pool resumes upstream receive after write drain", Execute::OnlyExplicit))
        {
            runTlsTestSection([&] { SC_TEST_EXPECT(checkDelayedTlsWriteClose(false, true)); });
        }

        if (test_section("shared pool recovers plaintext after write finish", Execute::OnlyExplicit))
        {
            runTlsTestSection([&] { SC_TEST_EXPECT(checkDelayedTlsWriteClose(true, false, true)); });
        }

        if (test_section("shared pool resumes upstream receive after write finish", Execute::OnlyExplicit))
        {
            runTlsTestSection([&] { SC_TEST_EXPECT(checkDelayedTlsWriteClose(false, true, true)); });
        }

        if (test_section("close during encrypted finish dispatch retires shutdown", Execute::OnlyExplicit))
        {
            runTlsTestSection([&] { SC_TEST_EXPECT(checkDelayedTlsWriteClose(false, false, false, true)); });
        }

        if (test_section("close during handshake drain dispatch retires copied listener", Execute::OnlyExplicit))
        {
            runTlsTestSection(
                [&]
                {
                    TlsBackendOptions options;
                    options.backend = TlsBackendKind::OpenSSL3;
                    TlsBackend backend;
                    SC_TEST_EXPECT(backend.init(options));
                    TlsConnection connection;
                    SC_TEST_EXPECT(connection.init(backend));
                    TlsTestBufferPool<4, 4096> buffers;
                    SC_TEST_EXPECT(buffers.init());
                    auto&                      pool = buffers.pool;
                    TlsManualEncryptedReadable input;
                    FixedTlsEncryptedWritable  output;
                    char                       outputMemory[4096];
                    output.storage = outputMemory;
                    SC_TEST_EXPECT(input.init(pool));
                    SC_TEST_EXPECT(output.init(pool));
                    TlsAsyncHandshakePump pump;
                    Result                closed = Result(false);
                    struct CloseState
                    {
                        TlsAsyncHandshakePump* pump;
                        Result*                result;
                    } state                     = {&pump, &closed};
                    Function<void()> closer     = [&state] { *state.result = state.pump->close(); };
                    auto             closerCopy = closer;
                    SC_TEST_EXPECT(output.eventDrain.addListener(move(closerCopy)));
                    SC_TEST_EXPECT(pump.init(connection, input, output));
                    TlsClientOptions clientOptions;
                    clientOptions.serverName = "localhost";
                    SC_TEST_EXPECT(pump.startClient(clientOptions));
                    SC_TEST_EXPECT(closed);
                    SC_TEST_EXPECT(not pump.isConnected());
                    SC_TEST_EXPECT(output.eventDrain.removeListener(closer));
                    SC_TEST_EXPECT(connection.close());
                    SC_TEST_EXPECT(backend.close());
                });
        }

        if (test_section("borrowed Schannel identity input validation", Execute::OnlyExplicit))
        {
            runTlsTestSection(
                [&]
                {
                    TlsBackend        backend;
                    TlsBackendOptions backendOptions;
#if SC_PLATFORM_WINDOWS
                    backendOptions.backend = TlsBackendKind::Schannel;
#elif SC_PLATFORM_APPLE
                    backendOptions.backend = TlsBackendKind::SecureTransport;
#else
                    backendOptions.backend = TlsBackendKind::Auto;
#endif
                    SC_TEST_EXPECT(backend.init(backendOptions));
                    TlsConnection connection;
                    SC_TEST_EXPECT(connection.init(backend));
                    TlsServerOptions options;
                    options.schannelBorrowedIdentity.leafCertificateDer = {"not DER", 7};
#if SC_PLATFORM_WINDOWS
                    const uint16_t keyName[] = {'a', 0};
                    options.schannelBorrowedIdentity.keyName =
                        StringSpan({reinterpret_cast<const char*>(keyName), sizeof(keyName) - sizeof(uint16_t)}, true,
                                   StringEncoding::Utf16);
                    options.schannelBorrowedIdentity.keyScope = TlsSchannelKeyScope::LocalMachine;
                    SC_TEST_EXPECT(
                        connection.startServer(options) ==
                        Result::Error(TlsResultCategory, TlsError::ConnectionSchannelBorrowedIdentityUnsupported));
                    options.schannelBorrowedIdentity.keyScope = TlsSchannelKeyScope::CurrentUser;
                    options.pkcs12Identity.data               = {"conflict", 8};
                    SC_TEST_EXPECT(
                        connection.startServer(options) ==
                        Result::Error(TlsResultCategory, TlsError::ConnectionSchannelBorrowedIdentityInvalid));
                    options.pkcs12Identity.data              = {};
                    options.schannelBorrowedIdentity.keyName = "narrow-name";
                    SC_TEST_EXPECT(
                        connection.startServer(options) ==
                        Result::Error(TlsResultCategory, TlsError::ConnectionSchannelBorrowedIdentityInvalid));
                    options.schannelBorrowedIdentity.keyName =
                        StringSpan({reinterpret_cast<const char*>(keyName), sizeof(keyName) - sizeof(uint16_t)}, true,
                                   StringEncoding::Utf16);
                    const auto expectInvalid = [&]
                    {
                        SC_TEST_EXPECT(connection.startServer(options).isError(
                            TlsResultCategory, TlsError::ConnectionSchannelBorrowedIdentityInvalid));
                        SC_TEST_EXPECT(connection.getState() == TlsConnectionState::Idle);
                    };
                    const auto expectPolicy = [&](TlsError error)
                    {
                        SC_TEST_EXPECT(connection.startServer(options).isError(TlsResultCategory, error));
                        SC_TEST_EXPECT(connection.getState() == TlsConnectionState::Idle);
                    };
                    options.minimumVersion = TlsVersion::TLS13;
                    if (backend.getCapabilities().supportsTLS13)
                        expectInvalid();
                    else
                        expectPolicy(TlsError::ConnectionSchannelMinimumTLSVersionNotSupported);
                    options.minimumVersion = TlsVersion::TLS12;
                    options.maximumVersion = TlsVersion::TLS13;
                    if (backend.getCapabilities().supportsTLS13)
                        expectInvalid();
                    else
                        expectPolicy(TlsError::ConnectionSchannelMaximumTLSVersionNotSupported);
                    options.maximumVersion = TlsVersion::Unknown;
                    StringSpan protocols[] = {"http/1.1"};
                    options.alpnProtocols  = protocols;
                    expectPolicy(TlsError::ConnectionSchannelServerALPNNotImplementedYet);
                    options.alpnProtocols      = {};
                    options.caCertificatesPath = "not-opened.pem";
                    expectPolicy(TlsError::ConnectionSchannelServerCustomCACertificatesAreNotImplementedYet);
                    options.caCertificatesPath = {};
                    TlsServerNameCertificate named;
                    options.serverNameCertificates = {&named, 1};
                    expectPolicy(TlsError::ConnectionSchannelSNICertificateSelectionNotImplementedYet);
                    options.serverNameCertificates = {};
                    options.verifyMode             = TlsVerifyMode::VerifyPeer;
                    expectPolicy(TlsError::ConnectionSchannelClientCertificateVerificationNotImplementedYet);
                    options.verifyMode          = TlsVerifyMode::Default;
                    const Span<const char> leaf = options.schannelBorrowedIdentity.leafCertificateDer;
                    options.schannelBorrowedIdentity.leafCertificateDer = {};
                    expectInvalid();
                    static char oversizedCertificate[16385]             = {};
                    options.schannelBorrowedIdentity.leafCertificateDer = oversizedCertificate;
                    expectInvalid();
                    options.schannelBorrowedIdentity.leafCertificateDer          = leaf;
                    const Span<const char> tooManyIntermediates[5]               = {};
                    options.schannelBorrowedIdentity.intermediateCertificatesDer = tooManyIntermediates;
                    expectInvalid();
                    const Span<const char> emptyIntermediate[1]                  = {};
                    options.schannelBorrowedIdentity.intermediateCertificatesDer = emptyIntermediate;
                    expectInvalid();
                    options.schannelBorrowedIdentity.intermediateCertificatesDer = {};
                    options.certificate.pemPrivateKey                            = {"conflict", 8};
                    expectInvalid();
                    options.certificate.pemPrivateKey = {};
                    const uint16_t embeddedNul[]      = {'a', 0, 'b', 0};
                    options.schannelBorrowedIdentity.keyName =
                        StringSpan({reinterpret_cast<const char*>(embeddedNul), sizeof(embeddedNul) - sizeof(uint16_t)},
                                   true, StringEncoding::Utf16);
                    expectInvalid();
                    options.schannelBorrowedIdentity.keyName =
                        StringSpan({reinterpret_cast<const char*>(keyName), sizeof(keyName) - sizeof(uint16_t)}, false,
                                   StringEncoding::Utf16);
                    expectInvalid();
                    options.schannelBorrowedIdentity.keyName =
                        StringSpan({reinterpret_cast<const char*>(keyName), sizeof(keyName) - sizeof(uint16_t)}, true,
                                   StringEncoding::Utf16);
                    SC_TEST_EXPECT(
                        connection.startServer(options) ==
                        Result::Error(TlsResultCategory, TlsError::ConnectionSchannelBorrowedIdentityInvalid));
#else
                    SC_TEST_EXPECT(
                        connection.startServer(options) ==
                        Result::Error(TlsResultCategory, TlsError::ConnectionSchannelBorrowedIdentityUnsupported));
#endif
                    SC_TEST_EXPECT(connection.getState() == TlsConnectionState::Idle);
                    SC_TEST_EXPECT(connection.close());
                    SC_TEST_EXPECT(backend.close());
                });
        }

#if SC_PLATFORM_WINDOWS
        if (test_section("borrowed Schannel preflight preserves caller inputs"))
        {
            runTlsTestSection(
                [&]
                {
                    TlsBackendOptions backendOptions;
                    backendOptions.backend = TlsBackendKind::Schannel;
                    TlsBackend backend;
                    SC_TEST_EXPECT(backend.init(backendOptions));
                    TlsConnection connection;
                    SC_TEST_EXPECT(connection.init(backend));

                    char leaf[16385] = {};
                    memcpy(leaf, "not DER", 7);
                    char intermediate[] = "bad DER";
                    char conflict[]     = "conflict";

                    uint16_t name[257];
                    for (size_t index = 0; index != 255; ++index)
                        name[index] = 'a';
                    name[255] = 0;
                    name[256] = 0;

                    Span<const char> intermediates[5];
                    for (auto& item : intermediates)
                        item = {intermediate, sizeof(intermediate) - 1};

                    TlsServerOptions baseline;
                    baseline.schannelBorrowedIdentity.leafCertificateDer = {leaf, 7};
                    baseline.schannelBorrowedIdentity.keyName            = StringSpan(
                        {reinterpret_cast<const char*>(name), 255 * sizeof(uint16_t)}, true, StringEncoding::Utf16);

                    const auto sameSpan = [](const auto& first, const auto& second)
                    { return first.data() == second.data() and first.sizeInBytes() == second.sizeInBytes(); };
                    const auto sameString = [](StringSpan first, StringSpan second)
                    {
                        return first.bytesWithoutTerminator() == second.bytesWithoutTerminator() and
                               first.sizeInBytes() == second.sizeInBytes() and
                               first.getEncoding() == second.getEncoding() and
                               first.isNullTerminated() == second.isNullTerminated();
                    };
                    const auto check = [&](TlsServerOptions options, bool entersNativeSetup,
                                           TlsError expected = TlsError::ConnectionSchannelBorrowedIdentityInvalid)
                    {
                        const TlsServerOptions before = options;

                        char beforeLeaf[sizeof(leaf)];
                        memcpy(beforeLeaf, leaf, sizeof(leaf));
                        uint16_t beforeName[257];
                        memcpy(beforeName, name, sizeof(name));
                        Span<const char> beforeIntermediates[5];
                        for (size_t index = 0; index != 5; ++index)
                            beforeIntermediates[index] = intermediates[index];

                        size_t setupsBefore       = 0;
                        size_t acquisitionsBefore = 0;
                        SC_TEST_EXPECT(
                            TlsTestHooks::schannelIdentityNativeCalls(backend, setupsBefore, acquisitionsBefore));
                        SC_TEST_EXPECT(connection.startServer(options).isError(TlsResultCategory, expected));
                        SC_TEST_EXPECT(connection.getState() == TlsConnectionState::Idle);
                        size_t setupsAfter       = 0;
                        size_t acquisitionsAfter = 0;
                        SC_TEST_EXPECT(
                            TlsTestHooks::schannelIdentityNativeCalls(backend, setupsAfter, acquisitionsAfter));
                        SC_TEST_EXPECT(setupsAfter - setupsBefore == (entersNativeSetup ? 1u : 0u));
                        SC_TEST_EXPECT(acquisitionsAfter == acquisitionsBefore);

                        SC_TEST_EXPECT(memcmp(beforeLeaf, leaf, sizeof(leaf)) == 0);
                        SC_TEST_EXPECT(memcmp(beforeName, name, sizeof(name)) == 0);
                        SC_TEST_EXPECT(memcmp(intermediate, "bad DER", sizeof(intermediate)) == 0);
                        SC_TEST_EXPECT(memcmp(conflict, "conflict", sizeof(conflict)) == 0);
                        for (size_t index = 0; index != 5; ++index)
                            SC_TEST_EXPECT(sameSpan(beforeIntermediates[index], intermediates[index]));

                        const auto& identityBefore = before.schannelBorrowedIdentity;
                        const auto& identityAfter  = options.schannelBorrowedIdentity;
                        SC_TEST_EXPECT(sameSpan(identityBefore.leafCertificateDer, identityAfter.leafCertificateDer));
                        SC_TEST_EXPECT(sameSpan(identityBefore.intermediateCertificatesDer,
                                                identityAfter.intermediateCertificatesDer));
                        SC_TEST_EXPECT(sameString(identityBefore.keyName, identityAfter.keyName));
                        SC_TEST_EXPECT(identityBefore.keyScope == identityAfter.keyScope);
                        SC_TEST_EXPECT(
                            sameSpan(before.certificate.pemCertificateChain, options.certificate.pemCertificateChain));
                        SC_TEST_EXPECT(sameSpan(before.certificate.pemPrivateKey, options.certificate.pemPrivateKey));
                        SC_TEST_EXPECT(sameSpan(before.pkcs12Identity.data, options.pkcs12Identity.data));
                        SC_TEST_EXPECT(sameString(before.pkcs12Identity.password, options.pkcs12Identity.password));
                        SC_TEST_EXPECT(before.pkcs12Identity.schannelKeyScope ==
                                       options.pkcs12Identity.schannelKeyScope);
                        SC_TEST_EXPECT(before.minimumVersion == options.minimumVersion and
                                       before.maximumVersion == options.maximumVersion and
                                       before.verifyMode == options.verifyMode);
                        SC_TEST_EXPECT(sameSpan(before.alpnProtocols, options.alpnProtocols));
                        SC_TEST_EXPECT(sameSpan(before.caCertificates, options.caCertificates));
                        SC_TEST_EXPECT(sameString(before.caCertificatesPath, options.caCertificatesPath));
                        SC_TEST_EXPECT(sameSpan(before.serverNameCertificates, options.serverNameCertificates));
                    };

                    // Malformed DER passes preflight, but cannot reach any persisted key.
                    check(baseline, true);
                    TlsServerOptions options = baseline;

                    options.minimumVersion = TlsVersion::TLS13;
                    if (backend.getCapabilities().supportsTLS13)
                        check(options, true);
                    else
                        check(options, false, TlsError::ConnectionSchannelMinimumTLSVersionNotSupported);
                    options                = baseline;
                    options.maximumVersion = TlsVersion::TLS13;
                    if (backend.getCapabilities().supportsTLS13)
                        check(options, true);
                    else
                        check(options, false, TlsError::ConnectionSchannelMaximumTLSVersionNotSupported);
                    options            = baseline;
                    options.verifyMode = TlsVerifyMode::VerifyPeer;
                    check(options, false, TlsError::ConnectionSchannelClientCertificateVerificationNotImplementedYet);
                    options                = baseline;
                    options.caCertificates = {conflict, sizeof(conflict) - 1};
                    check(options, false, TlsError::ConnectionSchannelServerCustomCACertificatesAreNotImplementedYet);
                    options                    = baseline;
                    options.caCertificatesPath = StringSpan::fromNullTerminated(conflict, StringEncoding::Ascii);
                    check(options, false, TlsError::ConnectionSchannelServerCustomCACertificatesAreNotImplementedYet);
                    options = baseline;

                    options.schannelBorrowedIdentity.keyName =
                        StringSpan::fromNullTerminated(conflict, StringEncoding::Ascii);
                    check(options, false);
                    options.schannelBorrowedIdentity.keyName = {};
                    check(options, false);
                    options = baseline;

                    options.pkcs12Identity.data = {conflict, sizeof(conflict) - 1};
                    check(options, false);
                    options = baseline;

                    options.pkcs12Identity.password = StringSpan::fromNullTerminated(conflict, StringEncoding::Ascii);
                    check(options, false);
                    options = baseline;

                    options.certificate.pemCertificateChain = {conflict, sizeof(conflict) - 1};
                    check(options, false);
                    options = baseline;

                    options.certificate.pemPrivateKey = {conflict, sizeof(conflict) - 1};
                    check(options, false);
                    options = baseline;

                    options.schannelBorrowedIdentity.keyScope = TlsSchannelKeyScope::LocalMachine;
                    check(options, false, TlsError::ConnectionSchannelBorrowedIdentityUnsupported);

                    options   = baseline;
                    name[255] = 'a';

                    options.schannelBorrowedIdentity.keyName = StringSpan(
                        {reinterpret_cast<const char*>(name), 256 * sizeof(uint16_t)}, true, StringEncoding::Utf16);
                    check(options, false);
                    name[255] = 0;
                    options   = baseline;

                    options.schannelBorrowedIdentity.keyName = StringSpan(
                        {reinterpret_cast<const char*>(name), 255 * sizeof(uint16_t)}, false, StringEncoding::Utf16);
                    check(options, false);
                    options = baseline;
                    name[1] = 0;
                    check(options, false);
                    name[1] = 'a';
                    options = baseline;

                    options.schannelBorrowedIdentity.keyName = StringSpan(
                        {reinterpret_cast<const char*>(name), 255 * sizeof(uint16_t) - 1}, true, StringEncoding::Utf16);
                    check(options, false);

                    options = baseline;

                    options.schannelBorrowedIdentity.leafCertificateDer = {leaf, 16384};
                    check(options, true);
                    options.schannelBorrowedIdentity.leafCertificateDer = leaf;
                    check(options, false);
                    options.schannelBorrowedIdentity.leafCertificateDer = {};
                    check(options, false);
                    options = baseline;

                    options.schannelBorrowedIdentity.intermediateCertificatesDer = {intermediates, 4};
                    check(options, true);
                    options.schannelBorrowedIdentity.intermediateCertificatesDer = intermediates;
                    check(options, false);
                    options.schannelBorrowedIdentity.intermediateCertificatesDer = {intermediates, 1};

                    intermediates[0] = {leaf, 16384};
                    check(options, true);
                    intermediates[0] = leaf;
                    check(options, false);
                    intermediates[0] = {};
                    check(options, false);
                    intermediates[0] = {intermediate, sizeof(intermediate) - 1};

                    check(baseline, true);
                    SC_TEST_EXPECT(connection.close());
                    SC_TEST_EXPECT(backend.close());
                });
        }

        if (test_section("borrowed Schannel credentials rollback and reuse", Execute::OnlyExplicit))
        {
            runTlsTestSection(
                [&]
                {
                    static TlsTestBorrowedIdentity fixture;
                    SC_TEST_EXPECT(fixture.load());
                    const TlsTestBorrowedIdentity original = fixture;

                    const auto inputsUnchanged = [&]
                    {
                        const auto sameSpan = [](const auto& first, const auto& second)
                        { return first.data() == second.data() and first.sizeInBytes() == second.sizeInBytes(); };
                        const auto& beforeIdentity = original.identity;
                        const auto& afterIdentity  = fixture.identity;
                        return memcmp(fixture.leaf, original.leaf, sizeof(fixture.leaf)) == 0 and
                               memcmp(fixture.intermediate, original.intermediate, sizeof(fixture.intermediate)) ==
                                   0 and
                               memcmp(fixture.wrongLeaf, original.wrongLeaf, sizeof(fixture.wrongLeaf)) == 0 and
                               memcmp(fixture.rootPem, original.rootPem, sizeof(fixture.rootPem)) == 0 and
                               memcmp(fixture.keyName, original.keyName, sizeof(fixture.keyName)) == 0 and
                               memcmp(fixture.missingKeyName, original.missingKeyName,
                                      sizeof(fixture.missingKeyName)) == 0 and
                               sameSpan(fixture.intermediates[0], original.intermediates[0]) and
                               sameSpan(fixture.wrongLeafDer, original.wrongLeafDer) and
                               sameSpan(fixture.rootCertificatePem, original.rootCertificatePem) and
                               sameSpan(beforeIdentity.leafCertificateDer, afterIdentity.leafCertificateDer) and
                               sameSpan(beforeIdentity.intermediateCertificatesDer,
                                        afterIdentity.intermediateCertificatesDer) and
                               beforeIdentity.keyName.bytesWithoutTerminator() ==
                                   afterIdentity.keyName.bytesWithoutTerminator() and
                               beforeIdentity.keyName.sizeInBytes() == afterIdentity.keyName.sizeInBytes() and
                               beforeIdentity.keyName.getEncoding() == afterIdentity.keyName.getEncoding() and
                               beforeIdentity.keyName.isNullTerminated() == afterIdentity.keyName.isNullTerminated() and
                               beforeIdentity.keyScope == afterIdentity.keyScope;
                    };
                    TlsTestSchannelKeys before[2];
                    SC_TEST_EXPECT(before[0].capture(false));
                    SC_TEST_EXPECT(before[1].capture(true));
                    TlsBackendOptions backendOptions;
                    backendOptions.backend       = TlsBackendKind::Schannel;
                    backendOptions.requireServer = true;
                    TlsBackend backend;
                    SC_TEST_EXPECT(backend.init(backendOptions));
                    TlsServerOptions options;
                    options.schannelBorrowedIdentity = fixture.identity;
                    TlsConnection connection;
                    SC_TEST_EXPECT(connection.init(backend));
                    options.schannelBorrowedIdentity.leafCertificateDer = fixture.wrongLeafDer;
                    SC_TEST_EXPECT(connection.startServer(options).isError(
                        TlsResultCategory, TlsError::ConnectionSchannelBorrowedIdentityMismatch));
                    SC_TEST_EXPECT(connection.getState() == TlsConnectionState::Idle);
                    SC_TEST_EXPECT(inputsUnchanged());
                    options.schannelBorrowedIdentity = fixture.identity;
                    options.schannelBorrowedIdentity.keyName =
                        StringSpan::fromNullTerminated(fixture.missingKeyName, StringEncoding::Utf16);
                    SC_TEST_EXPECT(connection.startServer(options).isError(
                        TlsResultCategory, TlsError::ConnectionSchannelBorrowedIdentityAcquisitionFailed));
                    SC_TEST_EXPECT(connection.getState() == TlsConnectionState::Idle);
                    SC_TEST_EXPECT(inputsUnchanged());
                    options.schannelBorrowedIdentity                             = fixture.identity;
                    const Span<const char> malformedIntermediate[]               = {{"not DER", 7}};
                    options.schannelBorrowedIdentity.intermediateCertificatesDer = malformedIntermediate;
                    SC_TEST_EXPECT(connection.startServer(options).isError(
                        TlsResultCategory, TlsError::ConnectionSchannelBorrowedIdentityInvalid));
                    SC_TEST_EXPECT(connection.getState() == TlsConnectionState::Idle);
                    SC_TEST_EXPECT(inputsUnchanged());
                    options.schannelBorrowedIdentity = fixture.identity;
                    SC_TEST_EXPECT(TlsTestHooks::failNextSchannelServerCredentialAcquisition(backend));
                    SC_TEST_EXPECT(connection.startServer(options).isError(
                        TlsResultCategory, TlsError::ConnectionSchannelServerCredentialAcquisitionFailed));
                    SC_TEST_EXPECT(connection.getState() == TlsConnectionState::Idle);
                    SC_TEST_EXPECT(inputsUnchanged());
                    for (int iteration = 0; iteration != 2; ++iteration)
                    {
                        SC_TEST_EXPECT(connection.startServer(options));
                        SC_TEST_EXPECT(connection.getState() == TlsConnectionState::Handshaking);
                        SC_TEST_EXPECT(inputsUnchanged());
                        SC_TEST_EXPECT(connection.close());
                        SC_TEST_EXPECT(inputsUnchanged());
                        SC_TEST_EXPECT(connection.init(backend));
                        SC_TEST_EXPECT(inputsUnchanged());
                    }
                    SC_TEST_EXPECT(connection.close());
                    {
                        TlsConnection destroyed;
                        SC_TEST_EXPECT(destroyed.init(backend));
                        SC_TEST_EXPECT(destroyed.startServer(options));
                    }
                    SC_TEST_EXPECT(inputsUnchanged());
                    size_t setups       = 0;
                    size_t acquisitions = 0;
                    SC_TEST_EXPECT(TlsTestHooks::schannelIdentityNativeCalls(backend, setups, acquisitions));
                    SC_TEST_EXPECT(setups == 7);
                    SC_TEST_EXPECT(acquisitions == 6);
                    SC_TEST_EXPECT(backend.close());
                    TlsTestSchannelKeys after[2];
                    SC_TEST_EXPECT(after[0].capture(false));
                    SC_TEST_EXPECT(after[1].capture(true));
                    SC_TEST_EXPECT(after[0].equals(before[0]));
                    SC_TEST_EXPECT(after[1].equals(before[1]));
                });
        }
#endif

        if (test_section("narrow-string providers reject UTF16 options", Execute::OnlyExplicit))
        {
            runTlsTestSection(
                [&]
                {
                    const uint16_t   text[] = {'a', 0};
                    const StringSpan utf16({reinterpret_cast<const char*>(text), sizeof(text) - sizeof(uint16_t)}, true,
                                           StringEncoding::Utf16);
                    const TlsBackendKind providers[] = {
                        TlsBackendKind::OpenSSL3,
#if SC_PLATFORM_LINUX
                        TlsBackendKind::GnuTLS,
#endif
                    };
                    for (TlsBackendKind provider : providers)
                    {
                        TlsBackendOptions options;
                        options.backend = provider;
                        TlsBackend backend;
                        SC_TEST_EXPECT(backend.init(options));
                        TlsConnection connection;
                        SC_TEST_EXPECT(connection.init(backend));
                        TlsClientOptions client;
                        client.serverName  = utf16;
                        const bool openSSL = provider == TlsBackendKind::OpenSSL3;
                        SC_TEST_EXPECT(connection.startClient(client).isError(
                            TlsResultCategory, openSSL ? TlsError::ConnectionOpenSSLServerNameNotUTF16
                                                       : TlsError::ConnectionGnuTLSServerNameNotUTF16));
                        client.serverName         = "localhost";
                        client.caCertificatesPath = utf16;
                        SC_TEST_EXPECT(connection.startClient(client).isError(
                            TlsResultCategory, openSSL ? TlsError::ConnectionOpenSSLCAPathNotUTF16
                                                       : TlsError::ConnectionGnuTLSCAPathNotUTF16));
                        TlsServerOptions server;
                        server.caCertificatesPath = utf16;
                        server.certificate        = LocalhostIdentity;
                        SC_TEST_EXPECT(connection.startServer(server).isError(
                            TlsResultCategory, openSSL ? TlsError::ConnectionOpenSSLCAPathNotUTF16
                                                       : TlsError::ConnectionGnuTLSCAPathNotUTF16));
                        SC_TEST_EXPECT(connection.getState() == TlsConnectionState::Idle);
                        SC_TEST_EXPECT(connection.close());
                        SC_TEST_EXPECT(backend.close());
                    }
                });
        }

#if SC_PLATFORM_WINDOWS
        if (test_section("Schannel rejects PKCS12 without importing keys"))
        {
            runTlsTestSection(
                [&]
                {
                    TlsTestSchannelKeys before[2];
                    SC_TEST_EXPECT(before[0].capture(false));
                    SC_TEST_EXPECT(before[1].capture(true));
                    TlsBackendOptions backendOptions;
                    backendOptions.backend = TlsBackendKind::Schannel;
                    TlsBackend backend;
                    SC_TEST_EXPECT(backend.init(backendOptions));
                    TlsConnection connection;
                    SC_TEST_EXPECT(connection.init(backend));
                    // Schannel rejects the identity type before parsing any PKCS#12 contents.
                    static char bytes[48 * 1024];
                    size_t      size = 0;
                    SC_TEST_EXPECT(decodeBase64({TestPkcs12Base64, sizeof(TestPkcs12Base64) - 1}, bytes, size));
                    const Span<const char> inputs[] = {{bytes, size}, {bytes, sizeof(bytes)}, {"malformed", 9}, {}};
                    TlsServerOptions       options;
                    options.pkcs12Identity.password = "wrong-or-right-does-not-matter";
                    for (const auto& input : inputs)
                    {
                        options.pkcs12Identity.data = input;
                        SC_TEST_EXPECT(connection.startServer(options).isError(
                            TlsResultCategory, TlsError::ConnectionSchannelPKCS12IdentityUnsupported));
                        SC_TEST_EXPECT(connection.getState() == TlsConnectionState::Idle);
                    }
                    SC_TEST_EXPECT(connection.close());
                    SC_TEST_EXPECT(backend.close());
                    TlsTestSchannelKeys after[2];
                    SC_TEST_EXPECT(after[0].capture(false));
                    SC_TEST_EXPECT(after[1].capture(true));
                    SC_TEST_EXPECT(after[0].equals(before[0]));
                    SC_TEST_EXPECT(after[1].equals(before[1]));
                });
        }
#endif

        if (test_section("structured errors and optional formatting"))
        {
            const Result failure = Result::Error(TlsResultCategory, TlsError::ConnectionMissingBackend);
            SC_TEST_EXPECT(failure.isError(TlsResultCategory, TlsError::ConnectionMissingBackend));
            char           output[64];
            const TlsError normalizationErrors[] = {TlsError::ConnectionSchannelIdentityNormalizationSymbolsMissing,
                                                    TlsError::ConnectionSchannelIdentityInspectionFailed,
                                                    TlsError::ConnectionSchannelIdentityCountInvalid,
                                                    TlsError::ConnectionSchannelIdentityNormalizationFailed,
                                                    TlsError::ConnectionSchannelIdentityNormalizationCapacity,
                                                    TlsError::ConnectionSchannelBorrowedIdentityInvalid,
                                                    TlsError::ConnectionSchannelBorrowedIdentityUnsupported,
                                                    TlsError::ConnectionSchannelBorrowedIdentitySymbolsMissing,
                                                    TlsError::ConnectionSchannelBorrowedIdentityAcquisitionFailed,
                                                    TlsError::ConnectionSchannelBorrowedIdentityMismatch,
                                                    TlsError::ConnectionSchannelPKCS12IdentityUnsupported,
                                                    TlsError::ConnectionWriteHalfCloseUnsupported,
                                                    TlsError::ConnectionCloseModeInvalid};
            for (TlsError error : normalizationErrors)
                SC_TEST_EXPECT(formatTlsError(error, output));
            const auto formatted = formatTlsError(failure, output);
            SC_TEST_EXPECT(formatted);
            SC_TEST_EXPECT(StringSpan::fromNullTerminated(output, StringEncoding::Utf8) == "Missing backend");
            const auto sizing = formatTlsError(failure, {});
            SC_TEST_EXPECT(sizing.status == ResultErrorFormatStatus::InsufficientCapacity);
            SC_TEST_EXPECT(sizing.requiredCapacity == formatted.requiredCapacity);
            char truncated[1] = {'x'};
            SC_TEST_EXPECT(formatTlsError(failure, truncated).status == ResultErrorFormatStatus::InsufficientCapacity);
            SC_TEST_EXPECT(truncated[0] == '\0');
            SC_TEST_EXPECT(formatTlsError(Result(true), output).status == ResultErrorFormatStatus::NotAnError);
            SC_TEST_EXPECT(formatTlsError(Result(false), output).status == ResultErrorFormatStatus::ForeignCategory);
            // The first reserved Network.framework code belongs to the isolated experiment.
            SC_TEST_EXPECT(formatTlsError(Result::Error(TlsResultCategory, 435u), output).status ==
                           ResultErrorFormatStatus::UnknownError);
            SC_TEST_EXPECT(formatTlsError(Result::Error(TlsResultCategory, 0xFFFFFFFFu), output).status ==
                           ResultErrorFormatStatus::UnknownError);
        }
        if (test_section("backend names and capabilities"))
        {
            runTlsTestSection(
                [&]
                {
                    SC_TEST_EXPECT(TlsBackend::nameOf(TlsBackendKind::Schannel) == "Schannel");
                    SC_TEST_EXPECT(TlsBackend::nameOf(TlsBackendKind::SecureTransport) == "SecureTransport");
                    SC_TEST_EXPECT(TlsBackend::nameOf(TlsBackendKind::GnuTLS) == "GnuTLS");
                    SC_TEST_EXPECT(TlsBackend::nameOf(TlsBackendKind::OpenSSL3) == "OpenSSL3");

                    const TlsBackendCapabilities schannel = TlsBackend::capabilitiesOf(TlsBackendKind::Schannel);
#if SC_PLATFORM_WINDOWS
                    SC_TEST_EXPECT(schannel.supportsClient);
                    SC_TEST_EXPECT(schannel.supportsServer);
                    SC_TEST_EXPECT(schannel.supportsTLS12);
#else
                    SC_TEST_EXPECT(not schannel.supportsClient);
                    SC_TEST_EXPECT(not schannel.supportsServer);
                    SC_TEST_EXPECT(not schannel.supportsTLS12);
#endif
#if SC_PLATFORM_WINDOWS && defined(ISC_REQ_MESSAGES) && defined(ASC_REQ_MESSAGES) &&                                   \
    defined(SECBUFFER_TRAFFIC_SECRETS) && defined(BCRYPT_AES_GCM_ALG_HANDLE) &&                                        \
    defined(SEC_I_CONTINUE_NEEDED_MESSAGE_OK)
                    SC_TEST_EXPECT(schannel.supportsTLS13);
#else
                    SC_TEST_EXPECT(not schannel.supportsTLS13);
#endif
                    SC_TEST_EXPECT(not schannel.supportsWriteHalfClose);
                    SC_TEST_EXPECT(not schannel.supportsALPN);

                    const TlsBackendCapabilities secureTransport =
                        TlsBackend::capabilitiesOf(TlsBackendKind::SecureTransport);
#if SC_PLATFORM_APPLE
                    SC_TEST_EXPECT(secureTransport.supportsClient);
                    SC_TEST_EXPECT(secureTransport.supportsServer);
                    SC_TEST_EXPECT(secureTransport.supportsTLS12);
#else
                    SC_TEST_EXPECT(not secureTransport.supportsClient);
                    SC_TEST_EXPECT(not secureTransport.supportsServer);
                    SC_TEST_EXPECT(not secureTransport.supportsTLS12);
#endif
                    SC_TEST_EXPECT(not secureTransport.supportsTLS13);
                    SC_TEST_EXPECT(not secureTransport.supportsWriteHalfClose);
                    SC_TEST_EXPECT(not secureTransport.supportsALPN);

                    const TlsBackendCapabilities networkFramework =
                        TlsBackend::capabilitiesOf(TlsBackendKind::NetworkFramework);
                    SC_TEST_EXPECT(not networkFramework.supportsClient);
                    SC_TEST_EXPECT(not networkFramework.supportsServer);
                    SC_TEST_EXPECT(not networkFramework.supportsTLS12);
                    SC_TEST_EXPECT(not networkFramework.supportsTLS13);
                    SC_TEST_EXPECT(not networkFramework.supportsALPN);
                    SC_TEST_EXPECT(not networkFramework.supportsWriteHalfClose);

                    const TlsBackendCapabilities gnuTLS = TlsBackend::capabilitiesOf(TlsBackendKind::GnuTLS);
#if SC_PLATFORM_LINUX
                    SC_TEST_EXPECT(gnuTLS.supportsClient);
                    SC_TEST_EXPECT(gnuTLS.supportsTLS12);
                    SC_TEST_EXPECT(gnuTLS.supportsTLS13);
                    SC_TEST_EXPECT(gnuTLS.supportsALPN);
                    SC_TEST_EXPECT(gnuTLS.supportsWriteHalfClose);
#else
                    SC_TEST_EXPECT(not gnuTLS.supportsClient);
                    SC_TEST_EXPECT(not gnuTLS.supportsTLS12);
                    SC_TEST_EXPECT(not gnuTLS.supportsTLS13);
                    SC_TEST_EXPECT(not gnuTLS.supportsALPN);
                    SC_TEST_EXPECT(not gnuTLS.supportsWriteHalfClose);
#endif

                    const TlsBackendCapabilities openSSL3 = TlsBackend::capabilitiesOf(TlsBackendKind::OpenSSL3);
#if SC_PLATFORM_LINUX || SC_PLATFORM_APPLE || SC_PLATFORM_WINDOWS
                    SC_TEST_EXPECT(openSSL3.supportsClient);
#else
                    SC_TEST_EXPECT(not openSSL3.supportsClient);
#endif
#if SC_PLATFORM_LINUX
                    SC_TEST_EXPECT(gnuTLS.supportsServer);
#else
                    SC_TEST_EXPECT(not gnuTLS.supportsServer);
#endif
#if SC_PLATFORM_LINUX || SC_PLATFORM_APPLE || SC_PLATFORM_WINDOWS
                    SC_TEST_EXPECT(openSSL3.supportsServer);
#else
                    SC_TEST_EXPECT(not openSSL3.supportsServer);
#endif
#if SC_PLATFORM_LINUX || SC_PLATFORM_APPLE || SC_PLATFORM_WINDOWS
                    SC_TEST_EXPECT(openSSL3.supportsTLS12);
                    SC_TEST_EXPECT(openSSL3.supportsTLS13);
                    SC_TEST_EXPECT(openSSL3.supportsALPN);
                    SC_TEST_EXPECT(openSSL3.supportsWriteHalfClose);
#else
                    SC_TEST_EXPECT(not openSSL3.supportsTLS12);
                    SC_TEST_EXPECT(not openSSL3.supportsTLS13);
                    SC_TEST_EXPECT(not openSSL3.supportsALPN);
                    SC_TEST_EXPECT(not openSSL3.supportsWriteHalfClose);
#endif

                    TlsBackendOptions tls12Client;
                    tls12Client.minimumVersion = TlsVersion::TLS12;
#if SC_PLATFORM_APPLE
                    SC_TEST_EXPECT(TlsBackend::canSatisfy(TlsBackendKind::SecureTransport, tls12Client));
#else
                    SC_TEST_EXPECT(not TlsBackend::canSatisfy(TlsBackendKind::SecureTransport, tls12Client));
#endif
                    SC_TEST_EXPECT(not TlsBackend::canSatisfy(TlsBackendKind::NetworkFramework, tls12Client));

                    TlsBackendOptions tls13Server;
                    tls13Server.minimumVersion = TlsVersion::TLS13;
                    tls13Server.requireServer  = true;
                    SC_TEST_EXPECT(not TlsBackend::canSatisfy(TlsBackendKind::SecureTransport, tls13Server));
                    SC_TEST_EXPECT(TlsBackend::canSatisfy(TlsBackendKind::Schannel, tls13Server) ==
                                   schannel.supportsTLS13);
#if SC_PLATFORM_LINUX
                    SC_TEST_EXPECT(TlsBackend::canSatisfy(TlsBackendKind::GnuTLS, tls13Server));
#else
                    SC_TEST_EXPECT(not TlsBackend::canSatisfy(TlsBackendKind::GnuTLS, tls13Server));
#endif

                    TlsBackendOptions tls12Server;
                    tls12Server.minimumVersion = TlsVersion::TLS12;
                    tls12Server.requireServer  = true;
#if SC_PLATFORM_APPLE
                    SC_TEST_EXPECT(TlsBackend::canSatisfy(TlsBackendKind::SecureTransport, tls12Server));
#else
                    SC_TEST_EXPECT(not TlsBackend::canSatisfy(TlsBackendKind::SecureTransport, tls12Server));
#endif
#if SC_PLATFORM_WINDOWS
                    SC_TEST_EXPECT(TlsBackend::canSatisfy(TlsBackendKind::Schannel, tls12Server));
#else
                    SC_TEST_EXPECT(not TlsBackend::canSatisfy(TlsBackendKind::Schannel, tls12Server));
#endif
                });
        }

        if (test_section("explicit unavailable backend fails"))
        {
            runTlsTestSection(
                [&]
                {
                    TlsBackend        backend;
                    TlsBackendOptions options;
                    options.backend = TlsBackendKind::None;
                    SC_TEST_EXPECT(not backend.init(options));
                    SC_TEST_EXPECT(not backend.isInitialized());

                    options.backend = TlsBackendKind::NetworkFramework;
                    Result result   = backend.init(options);
                    SC_TEST_EXPECT(resultEquals(
                        result, SC::Result::Error(SC::TlsResultCategory,
                                                  SC::TlsError::BackendRequestedBackendConnectionPumpNotImplemented)));
                    SC_TEST_EXPECT(not backend.isInitialized());
                });
        }

        if (test_section("obsolete and invalid protocol selections fail"))
        {
            runTlsTestSection(
                [&]
                {
                    {
                        TlsBackend        backend;
                        TlsBackendOptions options;
                        options.minimumVersion = TlsVersion::Unknown;
                        SC_TEST_EXPECT(
                            resultEquals(backend.init(options),
                                         SC::Result::Error(SC::TlsResultCategory,
                                                           SC::TlsError::BackendMinimumTLSVersionNotSupported)));
                    }

                    TlsBackend clientBackend;
                    if (not HasPlatformBackend)
                    {
                        SC_TEST_EXPECT(clientBackend.init().isError(TlsResultCategory,
                                                                    TlsError::BackendNoUsableTLSBackendAvailable));
                        SC_TEST_EXPECT(not clientBackend.isInitialized());
                        return;
                    }
                    SC_TEST_EXPECT(clientBackend.init());
                    {
                        TlsConnection connection;
                        SC_TEST_EXPECT(connection.init(clientBackend));

                        TlsClientOptions options;
                        options.minimumVersion = TlsVersion::Unknown;
                        SC_TEST_EXPECT(
                            resultEquals(connection.startClient(options),
                                         SC::Result::Error(SC::TlsResultCategory,
                                                           SC::TlsError::ConnectionMinimumTLSVersionNotSupported)));
                        SC_TEST_EXPECT(connection.close());
                    }
                    {
                        TlsConnection connection;
                        SC_TEST_EXPECT(connection.init(clientBackend));

                        TlsClientOptions options;
                        options.maximumVersion = static_cast<TlsVersion>(255);
                        SC_TEST_EXPECT(
                            resultEquals(connection.startClient(options),
                                         SC::Result::Error(SC::TlsResultCategory,
                                                           SC::TlsError::ConnectionMaximumTLSVersionNotSupported)));
                        SC_TEST_EXPECT(connection.close());
                    }
                    SC_TEST_EXPECT(clientBackend.close());

                    TlsBackendOptions serverBackendOptions;
                    serverBackendOptions.requireServer = true;

                    TlsBackend serverBackend;
                    SC_TEST_EXPECT(serverBackend.init(serverBackendOptions));

                    TlsConnection connection;
                    SC_TEST_EXPECT(connection.init(serverBackend));

                    TlsServerOptions serverOptions;
                    serverOptions.minimumVersion = TlsVersion::Unknown;
                    SC_TEST_EXPECT(
                        resultEquals(connection.startServer(serverOptions),
                                     SC::Result::Error(SC::TlsResultCategory,
                                                       SC::TlsError::ConnectionMinimumTLSVersionNotSupported)));
                    SC_TEST_EXPECT(connection.close());
                    SC_TEST_EXPECT(serverBackend.close());
                });
        }

        if (test_section("protocol preflight preserves idle connections"))
        {
            runTlsTestSection(
                [&]
                {
                    SC_TEST_EXPECT(TlsBackendOptions().minimumVersion == TlsVersion::TLS12);
                    SC_TEST_EXPECT(TlsClientOptions().minimumVersion == TlsVersion::TLS12);
                    SC_TEST_EXPECT(TlsClientOptions().maximumVersion == TlsVersion::Unknown);
                    SC_TEST_EXPECT(TlsServerOptions().minimumVersion == TlsVersion::TLS12);
                    SC_TEST_EXPECT(TlsServerOptions().maximumVersion == TlsVersion::Unknown);

                    TlsBackend backend;
#if SC_PLATFORM_WINDOWS || SC_PLATFORM_APPLE || SC_PLATFORM_LINUX
                    SC_TEST_EXPECT(backend.init());

                    TlsConnection connection;
                    SC_TEST_EXPECT(connection.init(backend));
                    for (unsigned role = 0; role < 2; ++role)
                    {
                        if (role != 0 and not backend.getCapabilities().supportsServer)
                            continue;
                        for (unsigned invalid = 0; invalid < 3; ++invalid)
                        {
                            TlsClientOptions client;
                            TlsServerOptions server;
                            const TlsVersion minimum = invalid == 0 ? TlsVersion::Unknown : TlsVersion::TLS13;
                            const TlsVersion maximum = invalid == 1 ? static_cast<TlsVersion>(255) : TlsVersion::TLS12;
                            client.minimumVersion = server.minimumVersion = minimum;
                            client.maximumVersion = server.maximumVersion = maximum;
                            const TlsError expected =
                                invalid == 0   ? TlsError::ConnectionMinimumTLSVersionNotSupported
                                : invalid == 1 ? TlsError::ConnectionMaximumTLSVersionNotSupported
                                               : TlsError::ConnectionMaximumTLSVersionLowerThanMinimumTLSVersion;
                            const Result result =
                                role == 0 ? connection.startClient(client) : connection.startServer(server);
                            SC_TEST_EXPECT(result.isError(TlsResultCategory, expected));
                            SC_TEST_EXPECT(connection.getState() == TlsConnectionState::Idle);
                            SC_TEST_EXPECT(connection.getInfo().negotiatedVersion == TlsVersion::Unknown);
                            SC_TEST_EXPECT(backend.isInitialized());
                            char   output[16];
                            size_t written = 99;
                            SC_TEST_EXPECT(connection.produceEncrypted(output, written));
                            SC_TEST_EXPECT(written == 0);
                        }
                    }
                    SC_TEST_EXPECT(connection.close());
                    SC_TEST_EXPECT(backend.close());
#if SC_PLATFORM_LINUX
                    // Exercise the fallback even on hosts where Auto selects GnuTLS.
                    TlsBackendOptions openssl;
                    openssl.backend = TlsBackendKind::OpenSSL3;
                    if (backend.init(openssl))
                    {
                        SC_TEST_EXPECT(connection.init(backend));
                        char   output[16];
                        size_t written = 99;
                        SC_TEST_EXPECT(connection.produceEncrypted(output, written));
                        SC_TEST_EXPECT(written == 0);
                        SC_TEST_EXPECT(connection.close());
                        SC_TEST_EXPECT(backend.close());
                    }
#endif
#endif

                    const TlsBackendKind candidates[] = {TlsBackendKind::Schannel, TlsBackendKind::SecureTransport,
                                                         TlsBackendKind::GnuTLS, TlsBackendKind::OpenSSL3};
                    for (TlsBackendKind candidate : candidates)
                    {
                        TlsBackendOptions options;
                        options.backend        = candidate;
                        options.minimumVersion = TlsVersion::TLS13;
                        const auto implemented = TlsBackend::capabilitiesOf(candidate);
                        SC_TEST_EXPECT(TlsBackend::canSatisfy(candidate, options) ==
                                       (implemented.supportsClient and implemented.supportsTLS13));
                        if (not implemented.supportsTLS13)
                        {
                            SC_TEST_EXPECT(backend.init(options).isError(
                                TlsResultCategory, TlsError::BackendRequestedBackendCannotSatisfyOptions));
                            SC_TEST_EXPECT(not backend.isInitialized());
                            SC_TEST_EXPECT(backend.getKind() == TlsBackendKind::None);
                        }
                    }
                    char diagnostic[128];
                    SC_TEST_EXPECT(
                        formatTlsError(TlsError::ConnectionMaximumTLSVersionLowerThanMinimumTLSVersion, diagnostic));
                });
        }

        if (test_section("backend failure clears state"))
        {
            runTlsTestSection(
                [&]
                {
                    TlsBackend        backend;
                    TlsBackendOptions unavailableOptions;
#if SC_PLATFORM_WINDOWS
                    unavailableOptions.backend = TlsBackendKind::SecureTransport;
#else
                    unavailableOptions.backend = TlsBackendKind::Schannel;
#endif
                    SC_TEST_EXPECT(not backend.init(unavailableOptions));
                    SC_TEST_EXPECT(not backend.isInitialized());
                    SC_TEST_EXPECT(backend.getKind() == TlsBackendKind::None);
                    SC_TEST_EXPECT(backend.getInfo().backendName.isEmpty());

                    TlsBackendOptions wrongRoleOptions;
#if SC_PLATFORM_WINDOWS
                    wrongRoleOptions.backend = TlsBackendKind::SecureTransport;
#elif SC_PLATFORM_APPLE
                    wrongRoleOptions.backend = TlsBackendKind::GnuTLS;
#else
                    wrongRoleOptions.backend = TlsBackendKind::Schannel;
#endif
                    wrongRoleOptions.requireServer = true;
                    SC_TEST_EXPECT(not backend.init(wrongRoleOptions));
                    SC_TEST_EXPECT(not backend.isInitialized());
                    SC_TEST_EXPECT(backend.close());
                    SC_TEST_EXPECT(backend.close());
                });
        }

        if (test_section("backend can reinitialize after close"))
        {
            runTlsTestSection(
                [&]
                {
                    TlsBackend backend;
                    Result     result = backend.init();
                    if (result)
                    {
                        SC_TEST_EXPECT(backend.isInitialized());
                        SC_TEST_EXPECT(backend.close());
                        SC_TEST_EXPECT(not backend.isInitialized());
                        SC_TEST_EXPECT(backend.init());
                        SC_TEST_EXPECT(backend.close());
                    }
                    else
                    {
                        SC_TEST_EXPECT(
                            result.isError(TlsResultCategory, TlsError::BackendNoUsableTLSBackendAvailable) !=
                            HasPlatformBackend);
                        SC_TEST_EXPECT(not backend.isInitialized());
                    }
                });
        }

#if SC_PLATFORM_APPLE
        if (test_section("Secure Transport runtime server capability"))
        {
            runTlsTestSection(
                [&]
                {
                    TlsBackendOptions serverOptions;
                    serverOptions.backend       = TlsBackendKind::SecureTransport;
                    serverOptions.requireServer = true;

                    TlsBackend serverBackend;
                    SC_TEST_EXPECT(TlsTestHooks::hideSecureTransportMemoryOnlyImport(serverBackend, true));
                    SC_TEST_EXPECT(resultEquals(
                        serverBackend.init(serverOptions),
                        SC::Result::Error(SC::TlsResultCategory,
                                          SC::TlsError::BackendSecureTransportMemoryPKCS12ImportUnavailable)));
                    SC_TEST_EXPECT(not serverBackend.isInitialized());

                    TlsBackendOptions clientOptions;
                    clientOptions.backend = TlsBackendKind::SecureTransport;

                    TlsBackend clientBackend;
                    SC_TEST_EXPECT(TlsTestHooks::hideSecureTransportMemoryOnlyImport(clientBackend, true));
                    SC_TEST_EXPECT(clientBackend.init(clientOptions));
                    SC_TEST_EXPECT(clientBackend.getCapabilities().supportsClient);
                    SC_TEST_EXPECT(not clientBackend.getCapabilities().supportsServer);
                    SC_TEST_EXPECT(clientBackend.close());

                    SC_TEST_EXPECT(TlsTestHooks::hideSecureTransportMemoryOnlyImport(clientBackend, false));
                });
        }
#endif

        if (test_section("backend remains loaded while connections borrow it"))
        {
            runTlsTestSection(
                [&]
                {
                    TlsBackend backend;
                    Result     backendResult = backend.init();
                    if (backendResult)
                    {
                        TlsConnection firstConnection;
                        TlsConnection secondConnection;

                        SC_TEST_EXPECT(firstConnection.init(backend));
                        SC_TEST_EXPECT(secondConnection.init(backend));
                        SC_TEST_EXPECT(resultEquals(
                            firstConnection.init(backend),
                            SC::Result::Error(SC::TlsResultCategory, SC::TlsError::ConnectionAlreadyInitialized)));
                        SC_TEST_EXPECT(resultEquals(
                            backend.close(), SC::Result::Error(SC::TlsResultCategory,
                                                               SC::TlsError::BackendActiveConnectionsClosedFirst)));
                        SC_TEST_EXPECT(backend.isInitialized());

                        SC_TEST_EXPECT(firstConnection.close());
                        SC_TEST_EXPECT(resultEquals(
                            backend.close(), SC::Result::Error(SC::TlsResultCategory,
                                                               SC::TlsError::BackendActiveConnectionsClosedFirst)));

                        {
                            TlsConnection idleConnection;
                            SC_TEST_EXPECT(idleConnection.init(backend));
                        }
                        SC_TEST_EXPECT(resultEquals(
                            backend.close(), SC::Result::Error(SC::TlsResultCategory,
                                                               SC::TlsError::BackendActiveConnectionsClosedFirst)));

                        SC_TEST_EXPECT(secondConnection.close());
                        SC_TEST_EXPECT(backend.close());
                        SC_TEST_EXPECT(not backend.isInitialized());
                        SC_TEST_EXPECT(backend.init());
                        SC_TEST_EXPECT(backend.close());
                    }
                    else
                    {
                        SC_TEST_EXPECT(
                            backendResult.isError(TlsResultCategory, TlsError::BackendNoUsableTLSBackendAvailable) !=
                            HasPlatformBackend);
                    }
                });
        }

#if SC_PLATFORM_LINUX
        if (test_section("Linux TLS13 async KeyUpdate preserves bidirectional data", Execute::OnlyExplicit))
        {
            runTlsTestSection(
                [&]
                {
                    for (bool gnuTLSServer : {false, true})
                        for (bool serverInitiates : {false, true})
                            for (bool deferWrites : {false, true})
                                for (bool abruptPeerEOF : {false, true})
                                    SC_TEST_EXPECT(expectAsyncKeyUpdate(gnuTLSServer, serverInitiates, deferWrites,
                                                                        abruptPeerEOF));
                });
        }

        if (test_section("Linux TLS13 KeyUpdate preserves fragmented application data", Execute::OnlyExplicit))
        {
            runTlsTestSection(
                [&]
                {
                    for (bool gnuTLSServer : {false, true})
                        for (bool serverInitiates : {false, true})
                            SC_TEST_EXPECT(expectLinuxKeyUpdate(gnuTLSServer, serverInitiates));
                });
        }

        if (test_section("GnuTLS drains TLS13 tickets before application data", Execute::OnlyExplicit))
        {
            runTlsTestSection([&] { SC_TEST_EXPECT(expectGnuTLSTicketsBeforePlaintext()); });
        }

        if (test_section("Linux providers explicit protocol versions", Execute::OnlyExplicit))
        {
            runTlsTestSection(
                [&]
                {
                    for (unsigned role = 0; role < 2; ++role)
                    {
                        const bool gnuTLSServer = role != 0;
                        SC_TEST_EXPECT(expectLinuxProtocolPair(gnuTLSServer, TlsVersion::TLS12, TlsVersion::TLS12));
                        SC_TEST_EXPECT(expectLinuxProtocolPair(gnuTLSServer, TlsVersion::TLS13, TlsVersion::TLS13));
                        SC_TEST_EXPECT(expectLinuxProtocolPair(gnuTLSServer, TlsVersion::TLS12, TlsVersion::TLS13));
                        SC_TEST_EXPECT(expectLinuxProtocolPair(gnuTLSServer, TlsVersion::TLS13, TlsVersion::TLS12));
                        SC_TEST_EXPECT(
                            expectLinuxProtocolPair(gnuTLSServer, TlsVersion::TLS13, TlsVersion::TLS13, true));
                        SC_TEST_EXPECT(
                            expectLinuxProtocolPair(gnuTLSServer, TlsVersion::TLS12, TlsVersion::TLS13, true));
                        SC_TEST_EXPECT(
                            expectLinuxProtocolPair(gnuTLSServer, TlsVersion::TLS13, TlsVersion::TLS12, true));
                    }
                });
        }

        if (test_section("GnuTLS rejects oversized certificate inputs"))
        {
            runTlsTestSection(
                [&]
                {
                    TlsBackendOptions backendOptions;
                    backendOptions.backend = TlsBackendKind::GnuTLS;

                    TlsBackend   backend;
                    const Result loaded = backend.init(backendOptions);
                    // The rootless Fil-C runtime supplies OpenSSL only.
                    if (SC_COMPILER_FILC and
                        loaded.isError(TlsResultCategory, TlsError::BackendGnuTLSLibraryUnavailable))
                    {
                        SC_TEST_EXPECT(not backend.isInitialized());
                        return;
                    }
                    SC_TEST_EXPECT(loaded);

                    char             byte     = 0;
                    constexpr size_t TooLarge = static_cast<size_t>(0xffffffffu) + 1u;

                    TlsClientOptions clientOptions;
                    clientOptions.verifyMode     = TlsVerifyMode::InsecureNoVerify;
                    clientOptions.caCertificates = {&byte, TooLarge};
                    SC_TEST_EXPECT(expectClientStartMessage(
                        backend, clientOptions,
                        SC::Result::Error(SC::TlsResultCategory, SC::TlsError::ConnectionGnuTLSCABufferTooLarge)));

                    clientOptions.caCertificates                  = {};
                    clientOptions.certificate.pemCertificateChain = {&byte, TooLarge};
                    clientOptions.certificate.pemPrivateKey       = {&byte, 1};
                    SC_TEST_EXPECT(expectClientStartMessage(
                        backend, clientOptions,
                        SC::Result::Error(SC::TlsResultCategory,
                                          SC::TlsError::ConnectionGnuTLSCertificateChainTooLarge)));

                    clientOptions.certificate.pemCertificateChain = {&byte, 1};
                    clientOptions.certificate.pemPrivateKey       = {&byte, TooLarge};
                    SC_TEST_EXPECT(expectClientStartMessage(
                        backend, clientOptions,
                        SC::Result::Error(SC::TlsResultCategory, SC::TlsError::ConnectionGnuTLSPrivateKeyTooLarge)));

                    TlsServerOptions serverOptions;
                    serverOptions.certificate.pemCertificateChain = {&byte, TooLarge};
                    serverOptions.certificate.pemPrivateKey       = {&byte, 1};
                    SC_TEST_EXPECT(expectServerStartError(
                        backend, serverOptions,
                        SC::Result::Error(SC::TlsResultCategory,
                                          SC::TlsError::ConnectionGnuTLSCertificateChainTooLarge)));

                    serverOptions.certificate.pemCertificateChain = {&byte, 1};
                    serverOptions.certificate.pemPrivateKey       = {&byte, TooLarge};
                    SC_TEST_EXPECT(expectServerStartError(
                        backend, serverOptions,
                        SC::Result::Error(SC::TlsResultCategory, SC::TlsError::ConnectionGnuTLSPrivateKeyTooLarge)));

                    SC_TEST_EXPECT(backend.close());
                });
        }

#endif

#if SC_PLATFORM_APPLE || SC_PLATFORM_LINUX
        if (test_section("OpenSSL required symbols", Execute::OnlyExplicit))
        {
            runTlsTestSection(
                [&]
                {
                    struct RequiredSymbol
                    {
                        const char* name;

                        Result error;
                    };
                    const RequiredSymbol symbols[] = {
                        {"SSL_CTX_set_default_verify_paths",
                         SC::Result::Error(SC::TlsResultCategory,
                                           SC::TlsError::BackendOpenSSL3DefaultTrustSymbolMissing)},
                        {"SSL_ctrl", SC::Result::Error(SC::TlsResultCategory,
                                                       SC::TlsError::BackendOpenSSL3SessionControlSymbolMissing)},
                        {"SSL_shutdown",
                         SC::Result::Error(SC::TlsResultCategory, SC::TlsError::BackendOpenSSL3ShutdownSymbolMissing)},
                    };

                    TlsBackendOptions options;
                    options.backend = TlsBackendKind::OpenSSL3;
                    for (const RequiredSymbol& symbol : symbols)
                    {
                        TlsBackend backend;
                        {
                            char copiedName[128] = {};
                            memcpy(copiedName, symbol.name, strlen(symbol.name) + 1);
                            SC_TEST_EXPECT(TlsTestHooks::hideSymbol(backend, TlsBackendKind::OpenSSL3, copiedName));
                            memset(copiedName, 'x', sizeof(copiedName));
                        }
                        SC_TEST_EXPECT(not TlsTestHooks::hideSymbol(backend, TlsBackendKind::OpenSSL3,
                                                                    "not-a-supported-test-symbol"));
                        TlsBackend unrelated;
                        SC_TEST_EXPECT(unrelated.init(options));
                        SC_TEST_EXPECT(unrelated.close());
                        SC_TEST_EXPECT(resultEquals(backend.init(options), symbol.error));
                        SC_TEST_EXPECT(not backend.isInitialized());
                        SC_TEST_EXPECT(backend.close());
                        SC_TEST_EXPECT(TlsTestHooks::hideSymbol(backend, TlsBackendKind::OpenSSL3, nullptr));
                        SC_TEST_EXPECT(backend.init(options));
                        SC_TEST_EXPECT(not TlsTestHooks::hideSymbol(backend, TlsBackendKind::OpenSSL3, symbol.name));
                        SC_TEST_EXPECT(backend.close());
                    }
                    TlsBackend backend;
                    SC_TEST_EXPECT(backend.init(options));
                    SC_TEST_EXPECT(backend.close());
                });
        }

#endif

#if SC_PLATFORM_LINUX
        if (test_section("Linux unavailable GnuTLS provider", Execute::OnlyExplicit))
        {
            runTlsTestSection(
                [&]
                {
                    TlsBackendOptions options;
                    options.backend = TlsBackendKind::GnuTLS;

                    TlsBackend backend;
                    SC_TEST_EXPECT(resultEquals(
                        backend.init(options),
                        SC::Result::Error(SC::TlsResultCategory, SC::TlsError::BackendGnuTLSLibraryUnavailable)));
                    SC_TEST_EXPECT(not backend.isInitialized());
                    SC_TEST_EXPECT(backend.getKind() == TlsBackendKind::None);
                });
        }

        if (test_section("Linux incomplete GnuTLS provider recovers", Execute::OnlyExplicit))
        {
            runTlsTestSection(
                [&]
                {
                    TlsBackendOptions options;
                    options.backend = TlsBackendKind::GnuTLS;

                    TlsBackend backend;
                    SC_TEST_EXPECT(resultEquals(
                        backend.init(options),
                        SC::Result::Error(SC::TlsResultCategory, SC::TlsError::BackendGnuTLSInitSymbolMissing)));
                    SC_TEST_EXPECT(not backend.isInitialized());

                    options.backend = TlsBackendKind::OpenSSL3;
                    SC_TEST_EXPECT(backend.init(options));
                    SC_TEST_EXPECT(backend.getKind() == TlsBackendKind::OpenSSL3);
                    SC_TEST_EXPECT(backend.close());

                    options.backend = TlsBackendKind::GnuTLS;
                    SC_TEST_EXPECT(resultEquals(
                        backend.init(options),
                        SC::Result::Error(SC::TlsResultCategory, SC::TlsError::BackendGnuTLSInitSymbolMissing)));
                    SC_TEST_EXPECT(not backend.isInitialized());
                    SC_TEST_EXPECT(backend.close());
                });
        }

        if (test_section("Linux incomplete providers reject Auto", Execute::OnlyExplicit))
        {
            runTlsTestSection(
                [&]
                {
                    TlsBackend backend;
                    SC_TEST_EXPECT(
                        resultEquals(backend.init(), SC::Result::Error(SC::TlsResultCategory,
                                                                       SC::TlsError::BackendGnuTLSInitSymbolMissing)));
                    SC_TEST_EXPECT(not backend.isInitialized());
                    SC_TEST_EXPECT(backend.getKind() == TlsBackendKind::None);
                    SC_TEST_EXPECT(backend.close());
                });
        }
#endif

        if (test_section("GnuTLS explicit backend probing"))
        {
            runTlsTestSection(
                [&]
                {
                    TlsBackend        backend;
                    TlsBackendOptions options;
                    options.backend = TlsBackendKind::GnuTLS;

                    Result result = backend.init(options);
                    if (result)
                    {
                        SC_TEST_EXPECT(backend.isInitialized());
                        SC_TEST_EXPECT(backend.getKind() == TlsBackendKind::GnuTLS);
                        SC_TEST_EXPECT(backend.getInfo().backendName == "GnuTLS");

                        TlsConnection connection;
                        SC_TEST_EXPECT(connection.init(backend));

                        TlsClientOptions clientOptions;
                        clientOptions.verifyMode = TlsVerifyMode::InsecureNoVerify;
                        SC_TEST_EXPECT(connection.startClient(clientOptions));
                        SC_TEST_EXPECT(connection.getState() == TlsConnectionState::Handshaking or
                                       connection.getState() == TlsConnectionState::Connected);

                        char   encrypted[4096];
                        size_t produced = 0;
                        SC_TEST_EXPECT(connection.produceEncrypted({encrypted, sizeof(encrypted)}, produced));
                        SC_TEST_EXPECT(produced > 0);

                        size_t consumed = 0;
                        SC_TEST_EXPECT(
                            resultEquals(connection.consumePlaintext({"hello", 5}, consumed),
                                         SC::Result::Error(SC::TlsResultCategory,
                                                           SC::TlsError::ConnectionGnuTLSConnectionNotEstablished)));
                        SC_TEST_EXPECT(connection.close());
                        SC_TEST_EXPECT(backend.close());
                    }
                    else
                    {
                        SC_TEST_EXPECT(not backend.isInitialized());
#if SC_PLATFORM_LINUX
                        SC_TEST_EXPECT(
                            resultEquals(result, SC::Result::Error(SC::TlsResultCategory,
                                                                   SC::TlsError::BackendGnuTLSLibraryUnavailable)) or
                            resultEquals(result, SC::Result::Error(SC::TlsResultCategory,
                                                                   SC::TlsError::BackendGnuTLSInitSymbolMissing)) or
                            resultEquals(result,
                                         SC::Result::Error(SC::TlsResultCategory,
                                                           SC::TlsError::BackendGnuTLSHandshakeSymbolMissing)) or
                            resultEquals(result, SC::Result::Error(SC::TlsResultCategory,
                                                                   SC::TlsError::BackendGnuTLSRecvSymbolMissing)) or
                            resultEquals(result, SC::Result::Error(SC::TlsResultCategory,
                                                                   SC::TlsError::BackendGnuTLSSendSymbolMissing)));
#else
                        SC_TEST_EXPECT(resultEquals(
                            result, SC::Result::Error(SC::TlsResultCategory,
                                                      SC::TlsError::BackendRequestedBackendCannotSatisfyOptions)));
#endif
                    }
                });
        }

        if (test_section("Secure Transport client pump starts handshake"))
        {
            checkClientPumpStarts(TlsBackendKind::SecureTransport);
        }

        if (test_section("Secure Transport client completes OpenSSL3 handshake and exchanges records"))
        {
            withMemoryConnections(
                {TlsBackendKind::SecureTransport}, {TlsBackendKind::OpenSSL3},
                [&](TlsConnection& client, TlsConnection& server, TlsBackend&, TlsBackend&)
                {
                    TlsClientOptions clientOptions;
                    clientOptions.serverName     = "localhost";
                    clientOptions.verifyMode     = TlsVerifyMode::InsecureNoVerify;
                    clientOptions.maximumVersion = TlsVersion::TLS12;

                    TlsServerOptions serverOptions;
                    serverOptions.certificate    = LocalhostIdentity;
                    serverOptions.maximumVersion = TlsVersion::TLS12;

                    SC_TEST_EXPECT(server.startServer(serverOptions));
                    SC_TEST_EXPECT(client.startClient(clientOptions));

                    char encryptedStorage[16384];
                    SC_TEST_EXPECT(
                        completeMemoryBIOHandshake(client, server, {encryptedStorage, sizeof(encryptedStorage)}));
                    SC_TEST_EXPECT(client.getState() == TlsConnectionState::Connected);
                    SC_TEST_EXPECT(server.getState() == TlsConnectionState::Connected);
                    SC_TEST_EXPECT(client.getInfo().negotiatedVersion == TlsVersion::TLS12);

                    const char clientMessage[] = "secure-transport";
                    size_t     consumed        = 0;
                    SC_TEST_EXPECT(client.consumePlaintext({clientMessage, sizeof(clientMessage) - 1}, consumed));
                    SC_TEST_EXPECT(consumed == sizeof(clientMessage) - 1);
                    SC_TEST_EXPECT(transferEncrypted(client, server, {encryptedStorage, sizeof(encryptedStorage)}));

                    char   plaintext[64];
                    size_t produced = 0;
                    SC_TEST_EXPECT(server.producePlaintext({plaintext, sizeof(plaintext)}, produced));
                    SC_TEST_EXPECT(bytesEqual({plaintext, produced}, {clientMessage, sizeof(clientMessage) - 1}));

                    bool closeNotifyComplete = false;
                    SC_TEST_EXPECT(client.closeSession(closeNotifyComplete));
                    SC_TEST_EXPECT(closeNotifyComplete);
                    SC_TEST_EXPECT(client.getState() == TlsConnectionState::SessionClosed);
                    SC_TEST_EXPECT(not client.hasReceivedCloseNotify());
                    SC_TEST_EXPECT(transferEncrypted(client, server, {encryptedStorage, sizeof(encryptedStorage)}));
                    produced = 123;
                    SC_TEST_EXPECT(server.producePlaintext({plaintext, sizeof(plaintext)}, produced));
                    SC_TEST_EXPECT(produced == 0);
                    SC_TEST_EXPECT(server.hasReceivedCloseNotify());
                    SC_TEST_EXPECT(server.getState() == TlsConnectionState::Closing);
                    closeMemoryConnections(client, server);
                });
        }

        if (test_section("GnuTLS client verifies OpenSSL3 server and exchanges records"))
        {
            withMemoryConnections(
                {TlsBackendKind::GnuTLS}, {TlsBackendKind::OpenSSL3},
                [&](TlsConnection& client, TlsConnection& server, TlsBackend&, TlsBackend&)
                {
                    static constexpr StringSpan caPath = "/tmp/sc-tls-gnutls-client-ca.pem";
                    SC_TEST_EXPECT(writeTestCertificateFile(caPath, LocalhostIdentity.pemCertificateChain));

                    StringSpan clientProtocols[] = {"h2", "http/1.1"};
                    StringSpan serverProtocols[] = {"http/1.1", "h2"};

                    TlsClientOptions clientOptions;
                    clientOptions.serverName         = "localhost";
                    clientOptions.verifyMode         = TlsVerifyMode::VerifyPeer;
                    clientOptions.caCertificatesPath = caPath;
                    clientOptions.alpnProtocols      = clientProtocols;

                    TlsServerOptions serverOptions;
                    serverOptions.certificate   = LocalhostIdentity;
                    serverOptions.alpnProtocols = serverProtocols;

                    SC_TEST_EXPECT(server.startServer(serverOptions));
                    SC_TEST_EXPECT(client.startClient(clientOptions));

                    char encryptedStorage[16384];
                    SC_TEST_EXPECT(
                        completeMemoryBIOHandshake(client, server, {encryptedStorage, sizeof(encryptedStorage)}));
                    SC_TEST_EXPECT(client.getState() == TlsConnectionState::Connected);
                    SC_TEST_EXPECT(server.getState() == TlsConnectionState::Connected);
                    SC_TEST_EXPECT(client.getInfo().negotiatedVersion != TlsVersion::Unknown);
                    SC_TEST_EXPECT(not client.getInfo().negotiatedProtocol.isEmpty());
                    SC_TEST_EXPECT(not client.getInfo().cipherName.isEmpty());
                    SC_TEST_EXPECT(client.getInfo().applicationProtocol == "http/1.1");

                    const char clientMessage[] = "hello";
                    size_t     consumed        = 0;
                    SC_TEST_EXPECT(client.consumePlaintext({clientMessage, sizeof(clientMessage) - 1}, consumed));
                    SC_TEST_EXPECT(consumed == sizeof(clientMessage) - 1);
                    SC_TEST_EXPECT(transferEncrypted(client, server, {encryptedStorage, sizeof(encryptedStorage)}));

                    char   plaintext[64];
                    size_t produced = 0;
                    SC_TEST_EXPECT(server.producePlaintext({plaintext, sizeof(plaintext)}, produced));
                    SC_TEST_EXPECT(bytesEqual({plaintext, produced}, {clientMessage, sizeof(clientMessage) - 1}));

                    bool closeNotifyComplete = false;
                    SC_TEST_EXPECT(client.closeNotify(closeNotifyComplete));
                    SC_TEST_EXPECT(closeNotifyComplete);
                    SC_TEST_EXPECT(client.getState() == TlsConnectionState::Closing);

                    const char serverMessage[] = "world";
                    consumed                   = 0;
                    SC_TEST_EXPECT(server.consumePlaintext({serverMessage, sizeof(serverMessage) - 1}, consumed));
                    SC_TEST_EXPECT(consumed == sizeof(serverMessage) - 1);

                    produced = 0;
                    for (int idx = 0; idx < 8 and produced == 0; ++idx)
                    {
                        SC_TEST_EXPECT(transferEncrypted(server, client, {encryptedStorage, sizeof(encryptedStorage)}));
                        SC_TEST_EXPECT(client.producePlaintext({plaintext, sizeof(plaintext)}, produced));
                    }
                    SC_TEST_EXPECT(bytesEqual({plaintext, produced}, {serverMessage, sizeof(serverMessage) - 1}));

                    SC_TEST_EXPECT(transferEncrypted(client, server, {encryptedStorage, sizeof(encryptedStorage)}));
                    produced = 123;
                    SC_TEST_EXPECT(server.producePlaintext({plaintext, sizeof(plaintext)}, produced));
                    SC_TEST_EXPECT(produced == 0);
                    SC_TEST_EXPECT(server.hasReceivedCloseNotify());
                    SC_TEST_EXPECT(server.getState() == TlsConnectionState::Closing);
                    closeMemoryConnections(client, server);
                });
        }

        if (test_section("GnuTLS client rejects untrusted OpenSSL3 server"))
        {
            withMemoryConnections(
                {TlsBackendKind::GnuTLS}, {TlsBackendKind::OpenSSL3},
                [&](TlsConnection& client, TlsConnection& server, TlsBackend&, TlsBackend&)
                {
                    TlsClientOptions clientOptions;
                    clientOptions.serverName     = "localhost";
                    clientOptions.verifyMode     = TlsVerifyMode::VerifyPeer;
                    clientOptions.caCertificates = {ApiLocalhostCertificate, sizeof(ApiLocalhostCertificate) - 1};

                    TlsServerOptions serverOptions;
                    serverOptions.certificate = LocalhostIdentity;

                    SC_TEST_EXPECT(server.startServer(serverOptions));
                    SC_TEST_EXPECT(client.startClient(clientOptions));

                    char         encryptedStorage[16384];
                    const Result handshake =
                        completeMemoryBIOHandshake(client, server, {encryptedStorage, sizeof(encryptedStorage)});
                    SC_TEST_EXPECT(not handshake);
                    SC_TEST_EXPECT(client.getState() == TlsConnectionState::Error);
                    closeMemoryConnections(client, server);
                });
        }

        if (test_section("GnuTLS server completes mutual TLS with OpenSSL3 client"))
        {
            checkMutualTls(TlsBackendKind::GnuTLS, true);
        }

        if (test_section("GnuTLS server rejects missing client certificate"))
        {
            checkMutualTls(TlsBackendKind::GnuTLS, false);
        }

        if (test_section("GnuTLS rejects explicit SNI certificate mapping"))
        {
            withMemoryConnections(
                {TlsBackendKind::OpenSSL3}, {TlsBackendKind::GnuTLS},
                [&](TlsConnection& client, TlsConnection& server, TlsBackend&, TlsBackend&)
                {
                    TlsServerNameCertificate namedCertificates[1];
                    namedCertificates[0].serverName  = "api.localhost";
                    namedCertificates[0].certificate = ApiLocalhostIdentity;

                    TlsServerOptions serverOptions;
                    serverOptions.certificate            = LocalhostIdentity;
                    serverOptions.serverNameCertificates = namedCertificates;

                    const Result result = server.startServer(serverOptions);
                    SC_TEST_EXPECT(not result);
                    SC_TEST_EXPECT(resultEquals(
                        result,
                        SC::Result::Error(SC::TlsResultCategory,
                                          SC::TlsError::ConnectionGnuTLSExplicitSNICertificateMappingNotImplemented)));
                    SC_TEST_EXPECT(server.getState() == TlsConnectionState::Idle);
                    closeMemoryConnections(client, server);
                });
        }

        if (test_section("GnuTLS rejects excessive ALPN protocol count"))
        {
            runTlsTestSection(
                [&]
                {
                    TlsBackendOptions backendOptions;
                    backendOptions.backend = TlsBackendKind::GnuTLS;

                    TlsBackend backend;
                    if (backend.init(backendOptions))
                    {
                        TlsConnection connection;
                        SC_TEST_EXPECT(connection.init(backend));

                        StringSpan protocols[65];
                        for (StringSpan& protocol : protocols)
                        {
                            protocol = "a";
                        }

                        TlsClientOptions options;
                        options.verifyMode    = TlsVerifyMode::InsecureNoVerify;
                        options.alpnProtocols = protocols;

                        const Result result = connection.startClient(options);
                        SC_TEST_EXPECT(not result);
                        SC_TEST_EXPECT(resultEquals(
                            result, SC::Result::Error(SC::TlsResultCategory,
                                                      SC::TlsError::ConnectionGnuTLSALPNProtocolCountExceeds64)));
                        SC_TEST_EXPECT(connection.getState() == TlsConnectionState::Idle);

                        SC_TEST_EXPECT(connection.close());
                        SC_TEST_EXPECT(backend.close());
                    }
                });
        }

        if (test_section("auto backend probing"))
        {
            runTlsTestSection(
                [&]
                {
                    TlsBackend backend;
                    Result     result = backend.init();
                    if (result)
                    {
                        SC_TEST_EXPECT(backend.isInitialized());
                        SC_TEST_EXPECT(backend.getKind() != TlsBackendKind::Auto);
                        SC_TEST_EXPECT(backend.getKind() != TlsBackendKind::None);
                        SC_TEST_EXPECT(not backend.getInfo().backendName.isEmpty());
#if SC_PLATFORM_LINUX
                        TlsBackendOptions gnuTLSOptions;
                        gnuTLSOptions.backend = TlsBackendKind::GnuTLS;
                        TlsBackend gnuTLSBackend;
                        Result     gnuTLSResult = gnuTLSBackend.init(gnuTLSOptions);
                        if (gnuTLSResult)
                        {
                            SC_TEST_EXPECT(backend.getKind() == TlsBackendKind::GnuTLS);
                            SC_TEST_EXPECT(gnuTLSBackend.close());
                        }
                        else
                        {
                            TlsBackendOptions openSSLOptions;
                            openSSLOptions.backend = TlsBackendKind::OpenSSL3;
                            TlsBackend openSSLBackend;
                            Result     openSSLResult = openSSLBackend.init(openSSLOptions);
                            if (openSSLResult)
                            {
                                SC_TEST_EXPECT(backend.getKind() == TlsBackendKind::OpenSSL3);
                                SC_TEST_EXPECT(openSSLBackend.close());
                            }
                        }
#endif
                        SC_TEST_EXPECT(backend.close());
                        SC_TEST_EXPECT(not backend.isInitialized());
                    }
                    else
                    {
                        SC_TEST_EXPECT(not backend.isInitialized());
                        SC_TEST_EXPECT(
                            result.isError(TlsResultCategory, TlsError::BackendNoUsableTLSBackendAvailable) !=
                            HasPlatformBackend);
                    }
                });
        }

        if (test_section("connection storage helper"))
        {
            runTlsTestSection(
                [&]
                {
                    TlsConnectionStorage<128, 64> storage;
                    SC_TEST_EXPECT(storage.connection.getState() == TlsConnectionState::Idle);
                    SC_TEST_EXPECT(storage.encryptedBuffer().sizeInBytes() == 128);
                    SC_TEST_EXPECT(storage.plaintextBuffer().sizeInBytes() == 64);

                    const TlsConnectionStorage<128, 64>& constStorage = storage;
                    SC_TEST_EXPECT(constStorage.encryptedBuffer().sizeInBytes() == 128);
                    SC_TEST_EXPECT(constStorage.plaintextBuffer().sizeInBytes() == 64);
                });
        }

        if (test_section("connection requires a usable backend"))
        {
            runTlsTestSection(
                [&]
                {
                    TlsConnection    connection;
                    TlsClientOptions clientOptions;
                    TlsServerOptions serverOptions;

                    SC_TEST_EXPECT(
                        resultEquals(connection.startClient(clientOptions),
                                     SC::Result::Error(SC::TlsResultCategory, SC::TlsError::ConnectionMissingBackend)));
                    SC_TEST_EXPECT(
                        resultEquals(connection.startServer(serverOptions),
                                     SC::Result::Error(SC::TlsResultCategory, SC::TlsError::ConnectionMissingBackend)));
                    SC_TEST_EXPECT(connection.getState() == TlsConnectionState::Idle);

                    TlsBackend backend;
                    Result     backendResult = backend.init();
                    if (backendResult)
                    {
                        clientOptions.verifyMode = TlsVerifyMode::InsecureNoVerify;
                        SC_TEST_EXPECT(connection.init(backend));
                        const Result startResult = connection.startClient(clientOptions);
                        SC_TEST_EXPECT(startResult);
                        SC_TEST_EXPECT(connection.getState() == TlsConnectionState::Handshaking or
                                       connection.getState() == TlsConnectionState::Connected);
                        SC_TEST_EXPECT(connection.close());
                        SC_TEST_EXPECT(backend.close());
                    }
                });
        }

#if SC_PLATFORM_WINDOWS || SC_PLATFORM_APPLE
        if (test_section("native server runtime availability"))
        {
            bool available = false;
            SC_TEST_EXPECT(expectNativeTlsServerAvailability(available));
        }
        if (test_section("native server runtime required", Execute::OnlyExplicit))
        {
            bool available = false;
            SC_TEST_EXPECT(expectNativeTlsServerAvailability(available));
            SC_TEST_EXPECT(available);
        }
#if SC_PLATFORM_APPLE
        if (test_section("native server rejects unsupported policy and invalid identities"))
        {
            runTlsTestSection(
                [&]
                {
                    bool available = false;
                    SC_TEST_EXPECT(expectNativeTlsServerAvailability(available));
                    if (not available)
                        return;
                    TlsBackendOptions backendOptions;
                    backendOptions.backend       = TlsBackendKind::SecureTransport;
                    backendOptions.requireServer = true;
                    TlsBackend backend;
                    SC_TEST_EXPECT(backend.init(backendOptions));

                    TlsPkcs12Identity defaultIdentity;
                    SC_TEST_EXPECT(defaultIdentity.schannelKeyScope == TlsSchannelKeyScope::CurrentUser);

                    char   identity[4096];
                    size_t identitySize = 0;
                    SC_TEST_EXPECT(
                        decodeBase64({TestPkcs12Base64, sizeof(TestPkcs12Base64) - 1}, identity, identitySize));

                    const auto check = [&](const TlsServerOptions& options, TlsError error)
                    {
                        SC_TEST_EXPECT(
                            expectServerStartError(backend, options, Result::Error(TlsResultCategory, error)));
                    };
                    check({}, TlsError::ConnectionSecureTransportPKCS12IdentityEmpty);

                    static constexpr char malformedIdentity[] = "not a PKCS#12 identity";
                    TlsServerOptions      options;
                    options.pkcs12Identity.data = {malformedIdentity, sizeof(malformedIdentity) - 1};
                    check(options, TlsError::ConnectionSecureTransportPKCS12IdentityImportFailed);

                    options                         = {};
                    options.pkcs12Identity.data     = {identity, identitySize};
                    options.pkcs12Identity.password = "wrong-password";
                    check(options, TlsError::ConnectionSecureTransportPKCS12IdentityImportFailed);

                    options                = {};
                    options.minimumVersion = TlsVersion::TLS13;
                    check(options, TlsError::ConnectionSecureTransportMinimumTLSVersionNotSupported);
                    options                = {};
                    options.maximumVersion = TlsVersion::TLS13;
                    check(options, TlsError::ConnectionSecureTransportMaximumTLSVersionNotSupported);

                    TlsServerOptions withIdentity;
                    withIdentity.pkcs12Identity.data = {identity, identitySize};
                    StringSpan protocols[]           = {"http/1.1"};
                    options                          = withIdentity;
                    options.alpnProtocols            = protocols;
                    check(options, TlsError::ConnectionSecureTransportServerALPNNotImplementedYet);

                    options                = withIdentity;
                    options.caCertificates = LocalhostIdentity.pemCertificateChain;
                    check(options, TlsError::ConnectionSecureTransportServerCustomCACertificatesAreNotImplementedYet);

                    TlsServerNameCertificate namedCertificate;
                    namedCertificate.serverName    = "api.localhost";
                    options                        = withIdentity;
                    options.serverNameCertificates = {&namedCertificate, 1};
                    check(options, TlsError::ConnectionSecureTransportSNICertificateSelectionNotImplementedYet);

                    options            = withIdentity;
                    options.verifyMode = TlsVerifyMode::VerifyPeer;
                    check(options, TlsError::ConnectionSecureTransportClientCertificateVerificationNotImplementedYet);

                    SC_TEST_EXPECT(backend.close());
                });
        }
#endif

#endif
        if (test_section("Schannel verified client requires server name"))
        {
            checkVerifiedClientRequiresServerName(TlsBackendKind::Schannel);
        }

#if SC_PLATFORM_WINDOWS
#ifdef SP_PROT_TLS1_3_CLIENT
        if (test_section("Schannel async control resumes records and queued writes"))
        {
            unsigned failed = 0;
            for (bool server : {false, true})
            {
                for (unsigned scenario = 0; scenario < 15; ++scenario)
                {
                    const auto result = runSchannelAsyncControlTest(server, scenario);
                    if (not result)
                    {
                        ++failed;
                        ::printf("Schannel async control failed: server=%d scenario=%u\n", server ? 1 : 0, scenario);
                    }
                    else
                        SC_TEST_EXPECT(result);
                }
            }
            ::fflush(stdout);
            SC_TEST_EXPECT(failed == 0);
        }
        if (test_section("Schannel async shutdown rejects pending control without mutation"))
        {
            for (bool server : {false, true})
            {
                for (bool queuedOutput : {false, true})
                {
                    SC_TEST_EXPECT(runSchannelAsyncShutdownAdmissionTest(server, queuedOutput));
                }
            }
        }
        if (test_section("Schannel core control continuation preserves records"))
        {
            unsigned failed = 0;
            for (bool server : {false, true})
            {
                for (unsigned scenario = 0; scenario < 21; ++scenario)
                {
                    const Result result = runSchannelRecordTest(server, scenario);
                    if (not result)
                    {
                        ++failed;
                        ::printf("Schannel core record case failed: server=%d scenario=%u\n", server ? 1 : 0, scenario);
                    }
                    else
                    {
                        SC_TEST_EXPECT(result);
                    }
                }
                for (bool queuedOutput : {false, true})
                {
                    const Result result = runSchannelPendingAbortTest(server, queuedOutput);
                    if (not result)
                    {
                        ++failed;
                        ::printf("Schannel pending abort case failed: server=%d queued=%d\n", server ? 1 : 0,
                                 queuedOutput ? 1 : 0);
                    }
                    else
                    {
                        SC_TEST_EXPECT(result);
                    }
                }
            }
            ::fflush(stdout);
            SC_TEST_EXPECT(failed == 0);
        }
        if (test_section("Schannel shared continuation step preserves queues"))
        {
            for (bool server : {false, true})
            {
                for (unsigned scenario = 0; scenario < 8; ++scenario)
                {
                    SC_TEST_EXPECT(runSchannelStepTest(server, scenario));
                }
                SC_TEST_EXPECT(runSchannelInitialStepTest(server, false));
                SC_TEST_EXPECT(runSchannelInitialStepTest(server, true));
                SC_TEST_EXPECT(runSchannelInitialStepTest(server, false, true));
                SC_TEST_EXPECT(runSchannelFullInputStepTest(server));
                SC_TEST_EXPECT(runSchannelFullOutputStepTest(server));
            }
        }

#endif

        if (test_section("Schannel credential protocol masks and runtime selection"))
        {
            SC_TEST_EXPECT(TlsTestHooks::schannelRuntimeForVersion(6, 7601, false) == 0);
            SC_TEST_EXPECT(TlsTestHooks::schannelRuntimeForVersion(10, 10240, false) == 0);
            SC_TEST_EXPECT(TlsTestHooks::schannelRuntimeForVersion(10, 17763, false) == 1);
            SC_TEST_EXPECT(TlsTestHooks::schannelRuntimeForVersion(10, 19045, false) == 1);
            SC_TEST_EXPECT(TlsTestHooks::schannelRuntimeForVersion(10, 20348, false) == 1);
            SC_TEST_EXPECT(TlsTestHooks::schannelRuntimeForVersion(10, 20348, true) == 2);
            SC_TEST_EXPECT(TlsTestHooks::schannelRuntimeForVersion(10, 22000, false) == 2);
            for (bool server : {false, true})
            {
                uint32_t       disabled = 0;
                const uint32_t tls12    = server ? SP_PROT_TLS1_2_SERVER : SP_PROT_TLS1_2_CLIENT;
                const uint32_t obsolete =
                    server ? SP_PROT_TLS1_SERVER | SP_PROT_TLS1_1_SERVER : SP_PROT_TLS1_CLIENT | SP_PROT_TLS1_1_CLIENT;
                SC_TEST_EXPECT(TlsTestHooks::schannelProtocols(server, TlsVersion::TLS12, TlsVersion::TLS12, disabled));
                SC_TEST_EXPECT((disabled & obsolete) == obsolete);
                SC_TEST_EXPECT((disabled & tls12) == 0);
#ifdef SP_PROT_TLS1_3_CLIENT
                const uint32_t tls13 = server ? SP_PROT_TLS1_3_SERVER : SP_PROT_TLS1_3_CLIENT;
                SC_TEST_EXPECT((disabled & tls13) == tls13);
                SC_TEST_EXPECT(TlsTestHooks::schannelProtocols(server, TlsVersion::TLS12, TlsVersion::TLS13, disabled));
                SC_TEST_EXPECT((disabled & (tls12 | tls13)) == 0);
                SC_TEST_EXPECT(
                    TlsTestHooks::schannelProtocols(server, TlsVersion::TLS13, TlsVersion::Unknown, disabled));
                SC_TEST_EXPECT((disabled & tls12) == tls12);
                SC_TEST_EXPECT((disabled & tls13) == 0);
#endif
                SC_TEST_EXPECT(
                    not TlsTestHooks::schannelProtocols(server, TlsVersion::TLS13, TlsVersion::TLS12, disabled));
                SC_TEST_EXPECT(
                    not TlsTestHooks::schannelProtocols(server, TlsVersion::Unknown, TlsVersion::TLS12, disabled));
            }
        }

        if (test_section("Schannel TLS13 selects message mode only for a TLS13 minimum"))
        {
            runTlsTestSection(
                [&]
                {
                    for (bool qualify : {false, true})
                    {
                        for (TlsVersion minimum : {TlsVersion::TLS12, TlsVersion::TLS13})
                        {
                            for (TlsVersion maximum : {TlsVersion::Unknown, TlsVersion::TLS12, TlsVersion::TLS13})
                            {
                                const bool expected =
                                    (minimum == TlsVersion::TLS12 and maximum != TlsVersion::TLS13) or
                                    (qualify and minimum == TlsVersion::TLS13 and maximum != TlsVersion::TLS12);
                                const Result policy =
                                    TlsTestHooks::checkSchannelVersionPolicy(qualify, minimum, maximum);
                                SC_TEST_EXPECT(static_cast<bool>(policy) == expected);
                            }
                        }
                    }
                    TlsBackend        backend;
                    TlsBackendOptions options;
                    options.backend        = TlsBackendKind::Schannel;
                    options.minimumVersion = TlsVersion::TLS13;
                    const bool eligible    = TlsBackend::canSatisfy(options.backend, options);
                    const bool initialized = static_cast<bool>(backend.init(options));
                    SC_TEST_EXPECT(not initialized or (eligible and TlsTestHooks::schannelRuntime(backend) == 2));
                    SC_TEST_EXPECT(backend.getCapabilities().supportsTLS13 == initialized);
                    SC_TEST_EXPECT(backend.close());
                    SC_TEST_EXPECT(backend.init());
                    SC_TEST_EXPECT(backend.getCapabilities().supportsTLS13 == initialized);
                    SC_TEST_EXPECT(backend.close());
                });
        }

#if defined(ISC_REQ_MESSAGES) and defined(ASC_REQ_MESSAGES) and defined(SECBUFFER_TRAFFIC_SECRETS) and                 \
    defined(BCRYPT_AES_GCM_ALG_HANDLE) and defined(SEC_I_CONTINUE_NEEDED_MESSAGE_OK)
        if (test_section("Schannel TLS13 record key vectors and limits"))
        {
            TlsBackendOptions options;
            options.backend = TlsBackendKind::Schannel;
            TlsBackend backend;
            SC_TEST_EXPECT(backend.init(options));
            if (TlsTestHooks::schannelRuntime(backend) == 2)
            {
                SC_TEST_EXPECT(TlsSchannelKeyTest::run(false));
                SC_TEST_EXPECT(TlsSchannelKeyTest::run(true));
            }
            SC_TEST_EXPECT(backend.close());
        }
#endif

#if defined(ISC_REQ_MESSAGES) and defined(ASC_REQ_MESSAGES) and defined(SECBUFFER_TRAFFIC_SECRETS) and                 \
    defined(BCRYPT_AES_GCM_ALG_HANDLE) and defined(SEC_I_CONTINUE_NEEDED_MESSAGE_OK)
        if (test_section("Schannel TLS13 message framing rejects oversized records and permits reuse"))
        {
            runTlsTestSection(
                [&]
                {
                    TlsBackendOptions options;
                    options.backend = TlsBackendKind::Schannel;
                    TlsBackend backend;
                    SC_TEST_EXPECT(backend.init(options));
                    if (TlsTestHooks::schannelRuntime(backend) != 2)
                    {
                        SC_TEST_EXPECT(backend.close());
                        return;
                    }
                    SC_TEST_EXPECT(backend.close());
                    options.minimumVersion = TlsVersion::TLS13;
                    SC_TEST_EXPECT(TlsBackend::canSatisfy(options.backend, options));
                    SC_TEST_EXPECT(backend.init(options));
                    SC_TEST_EXPECT(backend.getCapabilities().supportsTLS13);

                    TlsConnection    connection;
                    TlsClientOptions client;
                    client.serverName     = "localhost";
                    client.verifyMode     = TlsVerifyMode::InsecureNoVerify;
                    client.minimumVersion = TlsVersion::TLS13;
                    client.maximumVersion = TlsVersion::TLS13;
                    SC_TEST_EXPECT(connection.init(backend));
                    SC_TEST_EXPECT(connection.startClient(client));
                    SC_TEST_EXPECT(connection.getState() == TlsConnectionState::Handshaking);

                    char   encrypted[4096] = {};
                    size_t total           = 0;
                    while (total < sizeof(encrypted))
                    {
                        const size_t remaining = sizeof(encrypted) - total;
                        size_t       produced  = 0;
                        const Result result =
                            connection.produceEncrypted({encrypted + total, remaining < 17 ? remaining : 17}, produced);
                        SC_TEST_EXPECT(result);
                        if (not result or produced == 0)
                            break;
                        total += produced;
                    }
                    const auto* wire = reinterpret_cast<const unsigned char*>(encrypted);
                    SC_TEST_EXPECT(total > 9 and total < sizeof(encrypted));
                    SC_TEST_EXPECT(wire[0] == 22 and wire[1] == 3 and wire[5] == 1);
                    const size_t recordSize    = (size_t(wire[3]) << 8) | wire[4];
                    const size_t handshakeSize = (size_t(wire[6]) << 16) | (size_t(wire[7]) << 8) | wire[8];
                    SC_TEST_EXPECT(recordSize + 5 == total);
                    SC_TEST_EXPECT(handshakeSize + 9 == total);

                    // A compatibility CCS must not disturb a partial handshake envelope.
                    const char partial[] = {22, 3, 3, 0, 2, 2, 0, 20, 3, 3, 0, 1, 1};
                    size_t     accepted  = 0;
                    SC_TEST_EXPECT(connection.consumeEncrypted(partial, accepted) and accepted == sizeof(partial));

                    // Reject the header once its length becomes available, without waiting for the payload.
                    const char oversized[] = {22, 3, 3, 0x7f, 0x7f};
                    size_t     consumed    = 0;
                    SC_TEST_EXPECT(connection.consumeEncrypted({oversized, 4}, consumed));
                    SC_TEST_EXPECT(consumed == 4);
                    SC_TEST_EXPECT(connection.getState() == TlsConnectionState::Handshaking);
                    SC_TEST_EXPECT(not connection.consumeEncrypted({oversized + 4, 1}, consumed));
                    SC_TEST_EXPECT(connection.getState() == TlsConnectionState::Error);
                    size_t alertSize = 0;
                    SC_TEST_EXPECT(connection.produceEncrypted(encrypted, alertSize));
                    SC_TEST_EXPECT(alertSize == 7 and wire[0] == 21 and wire[5] == 2 and wire[6] == 22);
                    SC_TEST_EXPECT(connection.produceEncrypted(encrypted, alertSize) and alertSize == 0);
                    SC_TEST_EXPECT(connection.close());

                    SC_TEST_EXPECT(connection.init(backend));
                    SC_TEST_EXPECT(connection.startClient(client));
                    SC_TEST_EXPECT(connection.produceEncrypted(encrypted, total) and total > 0);
                    const char refused[] = {21, 3, 3, 0, 2, 2, 70}; // fatal protocol_version
                    const auto rejection = connection.consumeEncrypted(refused, consumed);
                    SC_TEST_EXPECT(rejection.isError(TlsResultCategory, TlsError::ConnectionSchannelHandshakeFailed));
                    SC_TEST_EXPECT(connection.getState() == TlsConnectionState::Error);
                    SC_TEST_EXPECT(connection.produceEncrypted(encrypted, alertSize) and alertSize == 0);
                    SC_TEST_EXPECT(connection.close());

                    client.minimumVersion = TlsVersion::TLS12;
                    SC_TEST_EXPECT(connection.init(backend));
                    SC_TEST_EXPECT(not connection.startClient(client)); // No mixed-range retry.
                    SC_TEST_EXPECT(connection.close());
                    client.maximumVersion = TlsVersion::Unknown;
                    client.serverName     = "localhost\0.invalid";
                    SC_TEST_EXPECT(connection.init(backend));
                    SC_TEST_EXPECT(not connection.startClient(client));
                    SC_TEST_EXPECT(connection.close());
                    client.serverName = "localhost";
                    SC_TEST_EXPECT(connection.init(backend));
                    SC_TEST_EXPECT(connection.startClient(client));
                    SC_TEST_EXPECT(connection.produceEncrypted(encrypted, total));
                    SC_TEST_EXPECT(total > 9 and wire[0] == 22 and wire[1] == 3 and wire[5] == 1);
                    SC_TEST_EXPECT(connection.close());
                    SC_TEST_EXPECT(backend.close());
                });
        }
#endif

        if (test_section("Schannel TLS13 exact client policy starts without keys", Execute::OnlyExplicit))
        {
            runTlsTestSection(
                [&]
                {
                    TlsBackend        backend;
                    TlsBackendOptions options;
                    options.backend        = TlsBackendKind::Schannel;
                    options.minimumVersion = TlsVersion::TLS13;
                    SC_TEST_EXPECT(backend.init(options));
                    TlsConnection connection;
                    SC_TEST_EXPECT(connection.init(backend));
                    TlsClientOptions client;
                    client.serverName     = "localhost";
                    client.minimumVersion = TlsVersion::TLS13;
                    client.maximumVersion = TlsVersion::TLS13;
                    SC_TEST_EXPECT(connection.startClient(client));
                    SC_TEST_EXPECT(connection.getState() == TlsConnectionState::Handshaking);
                    char   encrypted[4096];
                    size_t produced = 0;
                    SC_TEST_EXPECT(connection.produceEncrypted(encrypted, produced));
                    SC_TEST_EXPECT(produced > 0);
                    SC_TEST_EXPECT(connection.close());
                    SC_TEST_EXPECT(backend.close());
                });
        }

        if (test_section("Schannel modern and legacy TLS12 credentials start without keys", Execute::OnlyExplicit))
        {
            runTlsTestSection(
                [&]
                {
                    TlsBackendOptions options;
                    options.backend = TlsBackendKind::Schannel;
                    TlsBackend backend;
                    SC_TEST_EXPECT(backend.init(options));
                    const unsigned detected = TlsTestHooks::schannelRuntime(backend);
                    // This explicit qualification section requires a modern Windows runtime.
                    SC_TEST_EXPECT(detected != 0);
                    for (unsigned runtime : {0u, detected})
                    {
                        SC_TEST_EXPECT(TlsTestHooks::setSchannelRuntime(backend, runtime));
                        TlsConnection connection;
                        SC_TEST_EXPECT(connection.init(backend));
                        SC_TEST_EXPECT(not TlsTestHooks::setSchannelRuntime(backend, runtime));
                        TlsClientOptions client;
                        client.serverName     = "localhost";
                        client.maximumVersion = TlsVersion::TLS12;
                        SC_TEST_EXPECT(connection.startClient(client));
                        SC_TEST_EXPECT(connection.getState() == TlsConnectionState::Handshaking);
                        char   encrypted[4096];
                        size_t produced = 0;
                        SC_TEST_EXPECT(connection.produceEncrypted(encrypted, produced));
                        SC_TEST_EXPECT(produced > 0);
                        SC_TEST_EXPECT(connection.close());
                    }
                    SC_TEST_EXPECT(TlsTestHooks::setSchannelRuntime(backend, detected));
                    SC_TEST_EXPECT(backend.close());
                });
        }

#endif

        if (test_section("Schannel client rejects unsupported options precisely"))
        {
            checkNativeClientOptions(TlsBackendKind::Schannel);
        }

#if SC_PLATFORM_WINDOWS
        if (test_section("Schannel TLS13 server authenticates to independent peer", Execute::OnlyExplicit))
        {
            runTlsTestSection([&] { SC_TEST_EXPECT(runSchannelTLS13IndependentServer(report.mapPort(19133))); });
        }

        if (test_section("Schannel TLS13 client system-trust smoke", Execute::OnlyExplicit))
        {
            runTlsTestSection([&] { SC_TEST_EXPECT(runSchannelSystemTrustSmoke()); });
        }

        if (test_section("Schannel TLS13 client system-trust close", Execute::OnlyExplicit))
        {
            runTlsTestSection([&] { SC_TEST_EXPECT(runSchannelSystemTrustSmoke(0, false, true)); });
        }

        if (test_section("Schannel public TLS12 client system-trust close", Execute::OnlyExplicit))
        {
            runTlsTestSection([&] { SC_TEST_EXPECT(runSchannelSystemTrustSmoke(0, false, true, true)); });
        }

        if (test_section("Schannel TLS13 client rejects untrusted local peer", Execute::OnlyExplicit))
        {
            runTlsTestSection(
                [&]
                {
                    const auto result = runSchannelSystemTrustSmoke(report.mapPort(19137));
                    SC_TEST_EXPECT(result.isError(SC::TlsResultCategory,
                                                  SC::TlsError::ConnectionSchannelPeerCertificateNotTrusted));
                });
        }

        if (test_section("Schannel TLS13 client rejects wrong hostname", Execute::OnlyExplicit))
        {
            runTlsTestSection(
                [&]
                {
                    const auto result = runSchannelSystemTrustSmoke(0, true);
                    SC_TEST_EXPECT(result.isError(SC::TlsResultCategory,
                                                  SC::TlsError::ConnectionSchannelPeerCertificateNameMismatch));
                });
        }

        if (test_section("Schannel TLS13 client rejects TLS12-only local peer", Execute::OnlyExplicit))
        {
            runTlsTestSection(
                [&]
                {
                    const auto result = runSchannelSystemTrustSmoke(report.mapPort(19138));
                    SC_TEST_EXPECT(
                        result.isError(SC::TlsResultCategory, SC::TlsError::ConnectionSchannelHandshakeFailed));
                });
        }

#if defined(ISC_REQ_MESSAGES) and defined(ASC_REQ_MESSAGES)
        if (test_section("Schannel mixed server signals TLS12 downgrade", Execute::OnlyExplicit))
        {
            runTlsTestSection(
                [&]
                {
                    TlsBackendOptions options;
                    options.requireServer = true;
                    TlsBackend backend;
                    SC_TEST_EXPECT(backend.init(options));
                    TlsConnection client;
                    TlsConnection server;
                    SC_TEST_EXPECT(client.init(backend));
                    SC_TEST_EXPECT(server.init(backend));
                    static TlsTestBorrowedIdentity fixture;
                    SC_TEST_EXPECT(fixture.load());
                    TlsServerOptions listener;
                    listener.schannelBorrowedIdentity = fixture.identity;
                    listener.maximumVersion           = TlsVersion::TLS13;
                    SC_TEST_EXPECT(server.startServer(listener));
                    auto caller           = localhostClient(TlsVersion::TLS12, TlsVersion::TLS12);
                    caller.caCertificates = fixture.rootCertificatePem;
                    SC_TEST_EXPECT(client.startClient(caller));
                    char wire[16384];
                    SC_TEST_EXPECT(transferEncrypted(client, server, wire));
                    size_t produced = 0;
                    SC_TEST_EXPECT(server.produceEncrypted(wire, produced));
                    // Record header, ServerHello header, legacy version, 32-byte random.
                    SC_TEST_EXPECT(produced >= 43 and wire[0] == 22 and wire[5] == 2);
                    SC_TEST_EXPECT(memcmp(wire + 35, "DOWNGRD\x01", 8) == 0);
                    size_t consumed = 0;
                    SC_TEST_EXPECT(client.consumeEncrypted({wire, produced}, consumed));
                    SC_TEST_EXPECT(consumed == produced);
                    SC_TEST_EXPECT(completeMemoryBIOHandshake(client, server, wire));
                    SC_TEST_EXPECT(client.getInfo().negotiatedVersion == TlsVersion::TLS12);
                    closeMemoryConnections(client, server);
                    SC_TEST_EXPECT(backend.close());
                });
        }

        if (test_section("Schannel TLS13 orders fragmented KeyUpdate before application writes", Execute::OnlyExplicit))
        {
            static TlsTestBorrowedIdentity fixture;
            SC_TEST_EXPECT(fixture.loadLeaf());
            runTlsTestSection(
                [&]
                {
                    TlsBackendOptions options;
                    options.requireServer  = true;
                    options.minimumVersion = TlsVersion::TLS13;
                    TlsBackend backend;
                    SC_TEST_EXPECT(backend.init(options));

                    TlsConnection client;
                    TlsConnection server;
                    SC_TEST_EXPECT(client.init(backend));
                    SC_TEST_EXPECT(server.init(backend));
                    TlsServerOptions listener;
                    listener.schannelBorrowedIdentity = fixture.identity;
                    listener.minimumVersion           = TlsVersion::TLS13;
                    SC_TEST_EXPECT(server.startServer(listener));
                    TlsClientOptions caller;
                    caller.serverName     = "localhost";
                    caller.verifyMode     = TlsVerifyMode::InsecureNoVerify;
                    caller.minimumVersion = TlsVersion::TLS13;
                    SC_TEST_EXPECT(client.startClient(caller));
                    char wire[4096];
                    SC_TEST_EXPECT(completeMemoryBIOHandshake(client, server, wire));
                    SC_TEST_EXPECT(transferEncrypted(server, client, wire)); // Session ticket, if present.

                    const auto exchange = [&](TlsConnection& requester, TlsConnection& receiver)
                    {
                        SC_TEST_EXPECT(TlsTestHooks::schannelRequestUpdate(requester));
                        // Record header, four handshake bytes, inner content type and authentication tag.
                        SC_TEST_EXPECT(transferEncrypted(requester, receiver, {wire, 5 + 4 + 1 + 16}));
                        SC_TEST_EXPECT(TlsTestHooks::schannelControlPending(receiver));
                        size_t count = 0;
                        SC_TEST_EXPECT(receiver.consumePlaintext({"A", 1}, count) and count == 0);
                        SC_TEST_EXPECT(transferEncrypted(requester, receiver, wire));
                        SC_TEST_EXPECT(not TlsTestHooks::schannelControlPending(receiver));
                        SC_TEST_EXPECT(receiver.consumePlaintext({"A", 1}, count) and count == 0);
                        SC_TEST_EXPECT(transferEncrypted(receiver, requester, {wire, 1}));
                        SC_TEST_EXPECT(receiver.consumePlaintext({"A", 1}, count) and count == 0);
                        SC_TEST_EXPECT(transferEncrypted(receiver, requester, wire));
                        SC_TEST_EXPECT(receiver.consumePlaintext({"A", 1}, count) and count == 1);
                        SC_TEST_EXPECT(transferEncrypted(receiver, requester, wire));
                        char byte = 0;
                        SC_TEST_EXPECT(requester.producePlaintext({&byte, 1}, count) and count == 1 and byte == 'A');
                    };
                    exchange(client, server);
                    exchange(server, client);

                    // Queue both requests before delivering either. Every reciprocal update must
                    // drain before its sender can write application data under the next key.
                    const auto crossUpdates = [&](TlsConnection& first, TlsConnection& second)
                    {
                        SC_TEST_EXPECT(TlsTestHooks::schannelRequestUpdate(first));
                        SC_TEST_EXPECT(TlsTestHooks::schannelRequestUpdate(second));
                        SC_TEST_EXPECT(transferEncrypted(first, second, {wire, 5}));
                        SC_TEST_EXPECT(transferEncrypted(second, first, {wire, 5}));
                        // The hook emits two records (four and one payload bytes).
                        // Transfer just the rest of the original request in each direction.
                        constexpr size_t requestTail = 4 + 1 + 16 + 5 + 1 + 1 + 16;
                        SC_TEST_EXPECT(transferEncrypted(first, second, {wire, requestTail}));
                        SC_TEST_EXPECT(transferEncrypted(second, first, {wire, requestTail}));

                        size_t size = 0;
                        SC_TEST_EXPECT(first.consumePlaintext({"A", 1}, size) and size == 0);
                        SC_TEST_EXPECT(second.consumePlaintext({"B", 1}, size) and size == 0);
                        SC_TEST_EXPECT(transferEncrypted(first, second, {wire, 6}));
                        SC_TEST_EXPECT(transferEncrypted(second, first, {wire, 6}));
                        SC_TEST_EXPECT(transferEncrypted(first, second, wire));
                        SC_TEST_EXPECT(transferEncrypted(second, first, wire));

                        SC_TEST_EXPECT(first.consumePlaintext({"A", 1}, size) and size == 1);
                        SC_TEST_EXPECT(second.consumePlaintext({"B", 1}, size) and size == 1);
                        SC_TEST_EXPECT(transferEncrypted(first, second, {wire, 5}));
                        SC_TEST_EXPECT(transferEncrypted(second, first, {wire, 5}));
                        SC_TEST_EXPECT(transferEncrypted(first, second, wire));
                        SC_TEST_EXPECT(transferEncrypted(second, first, wire));
                        char byte = 0;
                        SC_TEST_EXPECT(first.producePlaintext({&byte, 1}, size) and size == 1 and byte == 'B');
                        SC_TEST_EXPECT(second.producePlaintext({&byte, 1}, size) and size == 1 and byte == 'A');
                    };
                    for (int round = 0; round < 8; ++round)
                    {
                        crossUpdates(client, server);
                        crossUpdates(server, client);
                    }

                    bool sentClose = false;
                    SC_TEST_EXPECT(client.closeSession(sentClose) and sentClose);
                    SC_TEST_EXPECT(transferEncrypted(client, server, {wire, 5}));
                    SC_TEST_EXPECT(not server.hasReceivedCloseNotify());
                    SC_TEST_EXPECT(transferEncrypted(client, server, wire));
                    SC_TEST_EXPECT(server.hasReceivedCloseNotify());
                    SC_TEST_EXPECT(server.closeSession(sentClose) and sentClose);
                    SC_TEST_EXPECT(server.close());
                    SC_TEST_EXPECT(client.close());

                    SC_TEST_EXPECT(server.init(backend));
                    SC_TEST_EXPECT(client.init(backend));
                    SC_TEST_EXPECT(server.startServer(listener));
                    SC_TEST_EXPECT(client.startClient(caller));
                    SC_TEST_EXPECT(completeMemoryBIOHandshake(client, server, wire));
                    SC_TEST_EXPECT(transferEncrypted(server, client, wire));

                    // At the AES-GCM limit the wire record contains 16 KiB, a type byte and a 16-byte tag.
                    static char block[16384] = {};
                    static char record[5 + sizeof(block) + 1 + 16];
                    size_t      count = 0;
                    SC_TEST_EXPECT(client.consumePlaintext(block, count) and count == sizeof(block));
                    SC_TEST_EXPECT(client.produceEncrypted(record, count) and count == sizeof(record));
                    SC_TEST_EXPECT(server.consumeEncrypted(record, count) and count == sizeof(record));
                    SC_TEST_EXPECT(server.producePlaintext(block, count) and count == sizeof(block));

                    // Authentication must fail closed, even if the record was previously valid.
                    SC_TEST_EXPECT(not server.consumeEncrypted(record, count));
                    SC_TEST_EXPECT(server.getState() == TlsConnectionState::Error);
                    SC_TEST_EXPECT(not server.producePlaintext(block, count) and count == 0);
                    SC_TEST_EXPECT(not server.consumeEncrypted(record, count) and count == 0);
                    SC_TEST_EXPECT(server.produceEncrypted(wire, count) and count == 24 and wire[0] == 23);
                    SC_TEST_EXPECT(server.produceEncrypted(wire, count) and count == 0);

                    const char oversized[] = {23, 3, 3, 0x40, 0x12};
                    SC_TEST_EXPECT(not client.consumeEncrypted(oversized, count));
                    SC_TEST_EXPECT(client.getState() == TlsConnectionState::Error);
                    SC_TEST_EXPECT(client.produceEncrypted(wire, count) and count == 24 and wire[0] == 23);
                    SC_TEST_EXPECT(server.close());
                    SC_TEST_EXPECT(client.close());

                    // Coalesce a requested update and a terminal header. The peer must authenticate
                    // the response first, then the alert, before the transport reports the error.
                    AsyncBufferView buffers[8];
                    char            memory[8 * 256];
                    SC_TEST_EXPECT(AsyncBuffersPool::sliceInEqualParts(buffers, memory, 8));
                    AsyncBuffersPool pool;
                    pool.setBuffers(buffers);
                    TlsManualEncryptedReadable input;
                    FixedTlsEncryptedWritable  output;
                    char                       sent[256];
                    output.storage         = sent;
                    output.deferCompletion = true;
                    SC_TEST_EXPECT(input.init(pool));
                    SC_TEST_EXPECT(output.init(pool));
                    TlsAsyncTransportStorage<> queues;
                    TlsAsyncTransport          transport;
                    TlsHandshakePumpEvents     events;
                    TlsAsyncTransportOptions   settings;
                    settings.sendCloseNotifyOnWritableEnd = false;
                    const auto prepareUpdate              = [&]
                    {
                        transport.onError.bind<TlsHandshakePumpEvents, &TlsHandshakePumpEvents::onError>(events);
                        SC_TEST_EXPECT(transport.init(backend, input, output, pool, queues.queues(), settings));
                        auto& receiver = transport.getConnection();
                        SC_TEST_EXPECT(receiver.startServer(listener));
                        SC_TEST_EXPECT(client.init(backend));
                        SC_TEST_EXPECT(client.startClient(caller));
                        SC_TEST_EXPECT(completeMemoryBIOHandshake(client, receiver, wire));
                        SC_TEST_EXPECT(transferEncrypted(receiver, client, wire));
                        SC_TEST_EXPECT(TlsAsyncTestHooks::activate(transport));
                        SC_TEST_EXPECT(TlsTestHooks::schannelRequestUpdate(client));
                        SC_TEST_EXPECT(client.produceEncrypted(wire, count) and count == 49);
                    };
                    prepareUpdate();
                    memcpy(wire + count, oversized, sizeof(oversized));
                    SC_TEST_EXPECT(input.emitEncrypted({wire, count + sizeof(oversized)}));
                    SC_TEST_EXPECT(output.pendingWrite.isValid() and output.used == 27 and events.errors == 0);
                    if (output.pendingWrite.isValid())
                        output.completePendingWrite();
                    SC_TEST_EXPECT(output.pendingWrite.isValid() and output.used == 51 and events.errors == 0);
                    if (output.pendingWrite.isValid())
                        output.completePendingWrite();
                    SC_TEST_EXPECT(events.errors == 1 and not output.pendingWrite.isValid());
                    SC_TEST_EXPECT(client.consumeEncrypted({sent, 27}, count) and count == 27);
                    SC_TEST_EXPECT(TlsTestHooks::schannelFatalAlert(client, {sent + 27, 24}, 22));
                    SC_TEST_EXPECT(transport.close());
                    SC_TEST_EXPECT(client.close());

                    // EOF during the second record of a fragmented update cannot authenticate closure.
                    events.errors = 0;
                    output.used   = 0;
                    prepareUpdate();
                    SC_TEST_EXPECT(input.emitEncrypted({wire, count - 1}));
                    SC_TEST_EXPECT(events.errors == 0 and output.used == 0);
                    input.eventEnd.emit();
                    SC_TEST_EXPECT(
                        events.errors == 1 and
                        events.lastError.isError(TlsResultCategory,
                                                 TlsError::AsyncDecryptStreamEncryptedStreamEndedWithoutCloseNotify));
                    SC_TEST_EXPECT(transport.close());

                    // Before the first key the same failure sends one plaintext alert.
                    output.used   = 0;
                    events.errors = 0;
                    SC_TEST_EXPECT(transport.init(backend, input, output, pool, queues.queues(), settings));
                    transport.onError.bind<TlsHandshakePumpEvents, &TlsHandshakePumpEvents::onError>(events);
                    SC_TEST_EXPECT(transport.startServer(listener));
                    SC_TEST_EXPECT(input.emitEncrypted(oversized));
                    SC_TEST_EXPECT(output.pendingWrite.isValid() and output.used == 7 and events.errors == 0);
                    if (output.pendingWrite.isValid())
                        output.completePendingWrite();
                    SC_TEST_EXPECT(sent[0] == 21 and sent[5] == 2 and sent[6] == 22 and events.errors == 1);
                    SC_TEST_EXPECT(transport.close());
                    SC_TEST_EXPECT(client.close());
                    SC_TEST_EXPECT(backend.close());
                });
            // These checks create their own peers. Release the large record-test
            // stack frame first, particularly on Windows ARM64.
            runTlsTestSection(
                [&]
                {
                    TlsBackendOptions options;
                    options.requireServer  = true;
                    options.minimumVersion = TlsVersion::TLS13;
                    TlsBackend backend;
                    SC_TEST_EXPECT(backend.init(options));
                    TlsServerOptions listener;
                    listener.schannelBorrowedIdentity = fixture.identity;
                    listener.minimumVersion           = TlsVersion::TLS13;
                    TlsClientOptions caller;
                    caller.serverName     = "localhost";
                    caller.verifyMode     = TlsVerifyMode::InsecureNoVerify;
                    caller.minimumVersion = TlsVersion::TLS13;
                    SC_TEST_EXPECT(checkSchannel13Handoff(backend, listener, caller));
                    SC_TEST_EXPECT(checkSchannel13Rejections(backend, listener, caller));
                    SC_TEST_EXPECT(backend.close());
                });
        }

#endif
        if (test_section("Schannel client and server exchange records", Execute::OnlyExplicit))
        {
            runTlsTestSection(
                [&]
                {
                    TlsBackendOptions backendOptions;
                    backendOptions.backend       = TlsBackendKind::Schannel;
                    backendOptions.requireServer = true;

                    TlsBackend backend;
                    SC_TEST_EXPECT(backend.init(backendOptions));

                    TlsConnection client;
                    TlsConnection server;
                    SC_TEST_EXPECT(client.init(backend));
                    SC_TEST_EXPECT(server.init(backend));

                    static TlsTestBorrowedIdentity fixture;
                    SC_TEST_EXPECT(fixture.load());
                    TlsServerOptions serverOptions;
                    serverOptions.schannelBorrowedIdentity = fixture.identity;
                    SC_TEST_EXPECT(server.startServer(serverOptions));

                    TlsClientOptions clientOptions;
                    clientOptions.serverName = "localhost";
                    clientOptions.verifyMode = TlsVerifyMode::InsecureNoVerify;
                    SC_TEST_EXPECT(client.startClient(clientOptions));

                    char encryptedStorage[4096];
                    SC_TEST_EXPECT(completeMemoryBIOHandshake(client, server, encryptedStorage));

                    static constexpr char plaintext[] = "Schannel server record";
                    size_t                consumed    = 0;
                    SC_TEST_EXPECT(client.consumePlaintext({plaintext, sizeof(plaintext) - 1}, consumed));
                    SC_TEST_EXPECT(consumed == sizeof(plaintext) - 1);
                    SC_TEST_EXPECT(transferEncrypted(client, server, encryptedStorage));

                    char   received[sizeof(plaintext)] = {};
                    size_t produced                    = 0;
                    SC_TEST_EXPECT(server.producePlaintext(received, produced));
                    SC_TEST_EXPECT(produced == sizeof(plaintext) - 1);
                    SC_TEST_EXPECT(bytesEqual({received, produced}, {plaintext, sizeof(plaintext) - 1}));

                    SC_TEST_EXPECT(client.close());
                    SC_TEST_EXPECT(server.close());
                    SC_TEST_EXPECT(backend.close());
                });
        }

        if (test_section("Schannel server rejects missing and malformed identities"))
        {
            runTlsTestSection(
                [&]
                {
                    TlsBackendOptions backendOptions;
                    backendOptions.backend       = TlsBackendKind::Schannel;
                    backendOptions.requireServer = true;

                    TlsBackend backend;
                    SC_TEST_EXPECT(backend.init(backendOptions));

                    {
                        TlsConnection connection;
                        SC_TEST_EXPECT(connection.init(backend));

                        TlsServerOptions serverOptions;
                        SC_TEST_EXPECT(
                            resultEquals(connection.startServer(serverOptions),
                                         SC::Result::Error(SC::TlsResultCategory,
                                                           SC::TlsError::ConnectionSchannelBorrowedIdentityInvalid)));
                        SC_TEST_EXPECT(connection.close());
                    }

                    {
                        TlsConnection connection;
                        SC_TEST_EXPECT(connection.init(backend));

                        static constexpr char malformedIdentity[] = "not a PKCS#12 identity";
                        TlsServerOptions      serverOptions;
                        serverOptions.pkcs12Identity.data = {malformedIdentity, sizeof(malformedIdentity) - 1};
                        SC_TEST_EXPECT(
                            resultEquals(connection.startServer(serverOptions),
                                         SC::Result::Error(SC::TlsResultCategory,
                                                           SC::TlsError::ConnectionSchannelPKCS12IdentityUnsupported)));
                        SC_TEST_EXPECT(connection.close());
                    }

                    SC_TEST_EXPECT(backend.close());
                });
        }

        if (test_section("Schannel client rejects malformed server handshake"))
        {
            runTlsTestSection(
                [&]
                {
                    TlsBackendOptions backendOptions;
                    backendOptions.backend = TlsBackendKind::Schannel;

                    TlsBackend backend;
                    SC_TEST_EXPECT(backend.init(backendOptions));

                    TlsConnection connection;
                    SC_TEST_EXPECT(connection.init(backend));

                    TlsClientOptions clientOptions;
                    clientOptions.serverName = "example.com";
                    clientOptions.verifyMode = TlsVerifyMode::InsecureNoVerify;
                    SC_TEST_EXPECT(connection.startClient(clientOptions));

                    static constexpr char malformedHandshake[] = {0x16, 0x03, 0x03, 0x00, 0x04, static_cast<char>(0xff),
                                                                  0x00, 0x00, 0x00};
                    size_t                consumed             = 0;
                    const Result          malformedResult = connection.consumeEncrypted(malformedHandshake, consumed);
                    SC_TEST_EXPECT(resultEquals(
                        malformedResult, SC::Result::Error(SC::TlsResultCategory,
                                                           SC::TlsError::ConnectionSchannelReceivedInvalidTLSMessage)));
                    SC_TEST_EXPECT(consumed == sizeof(malformedHandshake));
                    SC_TEST_EXPECT(connection.getState() == TlsConnectionState::Error);

                    SC_TEST_EXPECT(connection.close());
                    SC_TEST_EXPECT(backend.close());
                });
        }
#endif

#if SC_PLATFORM_APPLE
        if (test_section("Secure Transport client and server exchange records"))
        {
            runTlsTestSection(
                [&]
                {
                    bool available = false;
                    SC_TEST_EXPECT(expectNativeTlsServerAvailability(available));
                    if (not available)
                        return;
                    TlsBackendOptions serverBackendOptions;
                    serverBackendOptions.backend       = TlsBackendKind::SecureTransport;
                    serverBackendOptions.requireServer = true;

                    TlsBackendOptions clientBackendOptions;
                    clientBackendOptions.backend = TlsBackendKind::SecureTransport;

                    TlsBackend serverBackend;
                    TlsBackend clientBackend;
                    SC_TEST_EXPECT(serverBackend.init(serverBackendOptions));
                    SC_TEST_EXPECT(clientBackend.init(clientBackendOptions));

                    TlsConnection server;
                    TlsConnection client;
                    TlsConnection unrelated;
                    TlsTestHooks::observeWrites(client, true);
                    TlsTestHooks::observeWrites(server, true);
                    TlsTestHooks::observeWrites(unrelated, true);
                    SC_TEST_EXPECT(server.init(serverBackend));
                    SC_TEST_EXPECT(client.init(clientBackend));
                    SC_TEST_EXPECT(unrelated.init(clientBackend));

                    char   identity[4096];
                    size_t identitySize = 0;
                    SC_TEST_EXPECT(
                        decodeBase64({TestPkcs12Base64, sizeof(TestPkcs12Base64) - 1}, identity, identitySize));

                    TlsServerOptions serverOptions;
                    serverOptions.pkcs12Identity.data     = {identity, identitySize};
                    serverOptions.pkcs12Identity.password = "test";
                    SC_TEST_EXPECT(server.startServer(serverOptions));

                    TlsClientOptions clientOptions;
                    clientOptions.serverName     = "localhost";
                    clientOptions.maximumVersion = TlsVersion::TLS12;
                    clientOptions.verifyMode     = TlsVerifyMode::InsecureNoVerify;
                    SC_TEST_EXPECT(client.startClient(clientOptions));

                    char encryptedStorage[16384];
                    SC_TEST_EXPECT(completeMemoryBIOHandshake(client, server, encryptedStorage));
                    SC_TEST_EXPECT(client.getInfo().negotiatedVersion == TlsVersion::TLS12);
                    SC_TEST_EXPECT(server.getInfo().negotiatedVersion == TlsVersion::TLS12);

                    static constexpr char plaintext[] = "Secure Transport server record";
                    size_t                consumed    = 0;
                    SC_TEST_EXPECT(client.consumePlaintext({plaintext, sizeof(plaintext) - 1}, consumed));
                    SC_TEST_EXPECT(consumed == sizeof(plaintext) - 1);
                    SC_TEST_EXPECT(transferEncrypted(client, server, encryptedStorage));

                    char   received[sizeof(plaintext)] = {};
                    size_t produced                    = 0;
                    SC_TEST_EXPECT(server.producePlaintext(received, produced));
                    SC_TEST_EXPECT(produced == sizeof(plaintext) - 1);
                    SC_TEST_EXPECT(bytesEqual({received, produced}, {plaintext, sizeof(plaintext) - 1}));

                    size_t calls = 0;
                    size_t bytes = 0;
                    TlsTestHooks::readWrites(client, calls, bytes);
                    SC_TEST_EXPECT(calls == 1 and bytes == sizeof(plaintext) - 1);
                    TlsTestHooks::readWrites(server, calls, bytes);
                    SC_TEST_EXPECT(calls == 0 and bytes == 0);
                    TlsTestHooks::readWrites(unrelated, calls, bytes);
                    SC_TEST_EXPECT(calls == 0 and bytes == 0);

                    SC_TEST_EXPECT(server.consumePlaintext({"reply", 5}, consumed));
                    SC_TEST_EXPECT(consumed == 5);
                    TlsTestHooks::readWrites(server, calls, bytes);
                    SC_TEST_EXPECT(calls == 1 and bytes == 5);
                    TlsTestHooks::readWrites(client, calls, bytes);
                    SC_TEST_EXPECT(calls == 1 and bytes == sizeof(plaintext) - 1);

                    TlsTestHooks::observeWrites(client, false);
                    SC_TEST_EXPECT(client.consumePlaintext({"unobserved", 10}, consumed));
                    TlsTestHooks::readWrites(client, calls, bytes);
                    SC_TEST_EXPECT(calls == 0 and bytes == 0);

                    SC_TEST_EXPECT(client.close());
                    SC_TEST_EXPECT(server.close());
                    SC_TEST_EXPECT(unrelated.close());
                    SC_TEST_EXPECT(clientBackend.close());
                    SC_TEST_EXPECT(serverBackend.close());
                });
        }
#endif

        if (test_section("Secure Transport client rejects unsupported options precisely"))
        {
            checkNativeClientOptions(TlsBackendKind::SecureTransport);
        }

        if (test_section("Secure Transport verified client rejects untrusted OpenSSL3 server"))
        {
            runTlsTestSection([&] { SC_TEST_EXPECT(expectSecureTransportRejectsUntrustedServer()); });
        }

        if (test_section("Secure Transport verified client trusts custom CA"))
        {
            runTlsTestSection(
                [&]
                {
                    SC_TEST_EXPECT(expectSecureTransportTrustsCustomCA());
                    SC_TEST_EXPECT(expectSecureTransportTrustsCustomCA(false));
                });
        }

#if SC_PLATFORM_APPLE
        if (test_section("Secure Transport server identity allocation failure permits reuse"))
        {
            runTlsTestSection(
                [&]
                {
                    bool available = false;
                    SC_TEST_EXPECT(expectNativeTlsServerAvailability(available));
                    if (not available)
                        return;
                    TlsBackendOptions backendOptions;
                    backendOptions.backend       = TlsBackendKind::SecureTransport;
                    backendOptions.requireServer = true;
                    TlsBackend backend;
                    SC_TEST_EXPECT(backend.init(backendOptions));
                    char   identity[4096];
                    size_t identitySize = 0;
                    SC_TEST_EXPECT(
                        decodeBase64({TestPkcs12Base64, sizeof(TestPkcs12Base64) - 1}, identity, identitySize));
                    TlsServerOptions options;
                    options.pkcs12Identity.data     = {identity, identitySize};
                    options.pkcs12Identity.password = "test";
                    TlsConnection connection;
                    SC_TEST_EXPECT(connection.init(backend));
                    SC_TEST_EXPECT(TlsTestHooks::injectSecureTransportTrustFailure(backend, 7));
                    SC_TEST_EXPECT(connection.startServer(options).isError(
                        TlsResultCategory, TlsError::ConnectionSecureTransportPKCS12DataAllocationFailed));
                    SC_TEST_EXPECT(connection.close());
                    SC_TEST_EXPECT(TlsTestHooks::injectSecureTransportTrustFailure(backend, 0));
                    SC_TEST_EXPECT(connection.init(backend));
                    SC_TEST_EXPECT(connection.startServer(options));
                    SC_TEST_EXPECT(connection.getState() == TlsConnectionState::Handshaking);
                    SC_TEST_EXPECT(connection.close());
                    SC_TEST_EXPECT(backend.close());
                });
        }

        if (test_section("Secure Transport setup allocation failures permit reuse"))
        {
            runTlsTestSection(
                [&]
                {
                    for (unsigned failure = 6; failure <= 7; ++failure)
                        SC_TEST_EXPECT(expectSecureTransportTrustsCustomCA(true, failure));
                });
        }

        if (test_section("Secure Transport native setup failures release resources and permit reuse"))
        {
            runTlsTestSection(
                [&]
                {
                    for (unsigned failure = 8; failure <= 13; ++failure)
                        SC_TEST_EXPECT(expectSecureTransportTrustsCustomCA(true, failure));
                });
        }

        if (test_section("Secure Transport failed imports release owned roots and permit reuse"))
        {
            runTlsTestSection(
                [&]
                {
                    for (unsigned failure = 14; failure <= 15; ++failure)
                        SC_TEST_EXPECT(expectSecureTransportTrustsCustomCA(true, failure));
                });
        }

        if (test_section("Secure Transport immediate completion requires authenticated custom trust"))
        {
            runTlsTestSection(
                [&]
                {
                    TlsBackendOptions backendOptions;
                    backendOptions.backend = TlsBackendKind::SecureTransport;
                    TlsBackend backend;
                    SC_TEST_EXPECT(backend.init(backendOptions));
                    SC_TEST_EXPECT(TlsTestHooks::injectSecureTransportTrustFailure(backend, 5));
                    TlsConnection connection;
                    SC_TEST_EXPECT(connection.init(backend));
                    TlsClientOptions options;
                    options.serverName     = "api.localhost";
                    options.verifyMode     = TlsVerifyMode::VerifyPeer;
                    options.caCertificates = {AppleApiLocalhostCertificate, sizeof(AppleApiLocalhostCertificate) - 1};
                    options.maximumVersion = TlsVersion::TLS12;
                    SC_TEST_EXPECT(connection.startClient(options).isError(
                        TlsResultCategory, TlsError::ConnectionSecureTransportAuthenticationNotVerified));
                    SC_TEST_EXPECT(connection.getState() == TlsConnectionState::Error);
                    size_t processed = 99;
                    SC_TEST_EXPECT(not connection.consumePlaintext({"must-not-send", 13}, processed));
                    SC_TEST_EXPECT(processed == 0);
                    char plaintext[16];
                    processed = 99;
                    SC_TEST_EXPECT(not connection.producePlaintext(plaintext, processed));
                    SC_TEST_EXPECT(processed == 0);
                    SC_TEST_EXPECT(connection.close());
                    SC_TEST_EXPECT(TlsTestHooks::injectSecureTransportTrustFailure(backend, 0));
                    SC_TEST_EXPECT(connection.init(backend));
                    SC_TEST_EXPECT(connection.startClient(options));
                    SC_TEST_EXPECT(connection.getState() == TlsConnectionState::Handshaking);
                    SC_TEST_EXPECT(connection.close());
                    SC_TEST_EXPECT(backend.close());
                    SC_TEST_EXPECT(expectSecureTransportTrustsCustomCA());
                });
        }

        if (test_section("Secure Transport trust hooks are backend isolated across teardown"))
        {
            runTlsTestSection(
                [&]
                {
                    TlsBackendOptions options;
                    options.backend                    = TlsBackendKind::SecureTransport;
                    const unsigned ownedHookFailures[] = {4, 15};
                    for (unsigned failure : ownedHookFailures)
                    {
                        TlsBackend first;
                        TlsBackend second;
                        SC_TEST_EXPECT(first.init(options));
                        SC_TEST_EXPECT(second.init(options));
                        SC_TEST_EXPECT(TlsTestHooks::injectSecureTransportTrustFailure(first, failure));
                        SC_TEST_EXPECT(TlsTestHooks::injectSecureTransportTrustFailure(second, failure));
                        SC_TEST_EXPECT(first.close());
                        SC_TEST_EXPECT(TlsTestHooks::secureTransportFault(first) == 0);
                        SC_TEST_EXPECT(TlsTestHooks::secureTransportFault(second) == failure);
                        SC_TEST_EXPECT(TlsTestHooks::injectSecureTransportTrustFailure(second, failure));
                        SC_TEST_EXPECT(first.init(options));
                        SC_TEST_EXPECT(TlsTestHooks::secureTransportFault(first) == 0);
                        SC_TEST_EXPECT(TlsTestHooks::injectSecureTransportTrustFailure(first, failure));
                        SC_TEST_EXPECT(second.close());
                        SC_TEST_EXPECT(TlsTestHooks::secureTransportFault(first) == failure);
                        SC_TEST_EXPECT(TlsTestHooks::injectSecureTransportTrustFailure(first, failure));
                        SC_TEST_EXPECT(first.close());
                        {
                            TlsBackend owner;
                            SC_TEST_EXPECT(owner.init(options));
                            SC_TEST_EXPECT(TlsTestHooks::injectSecureTransportTrustFailure(owner, failure));
                        }
                        SC_TEST_EXPECT(second.init(options));
                        SC_TEST_EXPECT(TlsTestHooks::injectSecureTransportTrustFailure(second, failure));
                        SC_TEST_EXPECT(TlsTestHooks::injectSecureTransportTrustFailure(second, 0));
                        SC_TEST_EXPECT(second.close());
                        SC_TEST_EXPECT(expectSecureTransportTrustsCustomCA(true, failure));
                    }
                    SC_TEST_EXPECT(expectSecureTransportTrustsCustomCA());
                });
        }

        if (test_section("Secure Transport trust failures block plaintext and permit reuse"))
        {
            runTlsTestSection(
                [&]
                {
                    for (unsigned failure = 1; failure <= 4; ++failure)
                        SC_TEST_EXPECT(expectSecureTransportTrustsCustomCA(true, failure));
                });
        }

        if (test_section("Secure Transport rejects malformed anchors and remains reusable"))
        {
            runTlsTestSection(
                [&]
                {
                    TlsBackendOptions options;
                    options.backend = TlsBackendKind::SecureTransport;
                    TlsBackend backend;
                    SC_TEST_EXPECT(backend.init(options));
                    TlsConnection         connection;
                    static constexpr char invalidDer[] =
                        "-----BEGIN CERTIFICATE-----\nAAAA\n-----END CERTIFICATE-----\n";
                    static constexpr char emptyPem[] = "-----BEGIN CERTIFICATE-----\n-----END CERTIFICATE-----\n";
                    static constexpr char encryptedKey[] =
                        "-----BEGIN ENCRYPTED PRIVATE KEY-----\nAAAA\n-----END ENCRYPTED PRIVATE KEY-----\n";
                    static constexpr char nonCertificateDer[] =
                        "-----BEGIN CERTIFICATE-----\nMAMCAQE=\n-----END CERTIFICATE-----\n";

                    char mixedBundle[sizeof(AppleApiLocalhostCertificate) + sizeof(ApiLocalhostPrivateKey) - 2];
                    memcpy(mixedBundle, AppleApiLocalhostCertificate, sizeof(AppleApiLocalhostCertificate) - 1);
                    memcpy(mixedBundle + sizeof(AppleApiLocalhostCertificate) - 1, ApiLocalhostPrivateKey,
                           sizeof(ApiLocalhostPrivateKey) - 1);

                    const Span<const char> invalidAnchors[] = {
                        {"not PEM", 7},
                        {ApiLocalhostPrivateKey, sizeof(ApiLocalhostPrivateKey) - 1},
                        {invalidDer, sizeof(invalidDer) - 1},
                        {emptyPem, sizeof(emptyPem) - 1},
                        {encryptedKey, sizeof(encryptedKey) - 1},
                        {nonCertificateDer, sizeof(nonCertificateDer) - 1},
                        { mixedBundle,
                          sizeof(mixedBundle) }};
                    for (Span<const char> anchors : invalidAnchors)
                    {
                        SC_TEST_EXPECT(connection.init(backend));
                        TlsClientOptions clientOptions;
                        clientOptions.serverName     = "api.localhost";
                        clientOptions.caCertificates = anchors;
                        SC_TEST_EXPECT(
                            resultEquals(connection.startClient(clientOptions),
                                         Result::Error(TlsResultCategory,
                                                       TlsError::ConnectionSecureTransportCACertificateImportFailed)));
                        SC_TEST_EXPECT(connection.getState() == TlsConnectionState::Error);
                        SC_TEST_EXPECT(connection.close());
                    }
                    SC_TEST_EXPECT(connection.init(backend));
                    TlsClientOptions clientOptions;
                    clientOptions.serverName     = "api.localhost";
                    clientOptions.caCertificates = {AppleApiLocalhostCertificate,
                                                    sizeof(AppleApiLocalhostCertificate) - 1};
                    SC_TEST_EXPECT(connection.startClient(clientOptions));
                    SC_TEST_EXPECT(connection.close());
                    SC_TEST_EXPECT(backend.close());
                });
        }

        if (test_section("Secure Transport custom trust fails closed on missing APIs"))
        {
            runTlsTestSection(
                [&]
                {
                    const char* symbols[] = {"SSLCopyPeerTrust", "SecTrustSetAnchorCertificates",
                                             "SecTrustSetAnchorCertificatesOnly", "SecTrustEvaluateWithError",
                                             "CFErrorGetCode"};
                    for (const char* symbol : symbols)
                    {
                        TlsBackendOptions options;
                        options.backend = TlsBackendKind::SecureTransport;
                        TlsBackend backend;
                        {
                            char copiedName[128] = {};
                            memcpy(copiedName, symbol, strlen(symbol) + 1);
                            SC_TEST_EXPECT(
                                TlsTestHooks::hideSymbol(backend, TlsBackendKind::SecureTransport, copiedName));
                            memset(copiedName, 'x', sizeof(copiedName));
                        }
                        SC_TEST_EXPECT(not TlsTestHooks::hideSymbol(backend, TlsBackendKind::SecureTransport,
                                                                    "not-a-supported-test-symbol"));
                        SC_TEST_EXPECT(backend.init(options));
                        SC_TEST_EXPECT(not TlsTestHooks::hideSymbol(backend, TlsBackendKind::SecureTransport, nullptr));
                        TlsConnection connection;
                        SC_TEST_EXPECT(connection.init(backend));
                        TlsClientOptions clientOptions;
                        clientOptions.serverName     = "api.localhost";
                        clientOptions.caCertificates = {AppleApiLocalhostCertificate,
                                                        sizeof(AppleApiLocalhostCertificate) - 1};
                        TlsBackend unrelated;
                        SC_TEST_EXPECT(unrelated.init(options));
                        TlsConnection unrelatedConnection;
                        SC_TEST_EXPECT(unrelatedConnection.init(unrelated));
                        SC_TEST_EXPECT(unrelatedConnection.startClient(clientOptions));
                        SC_TEST_EXPECT(unrelatedConnection.close());
                        SC_TEST_EXPECT(unrelated.close());
                        SC_TEST_EXPECT(
                            resultEquals(connection.startClient(clientOptions),
                                         Result::Error(TlsResultCategory,
                                                       TlsError::ConnectionSecureTransportCustomTrustSymbolsMissing)));
                        SC_TEST_EXPECT(connection.getState() == TlsConnectionState::Error);
                        SC_TEST_EXPECT(connection.close());
                        SC_TEST_EXPECT(connection.init(backend));
                        clientOptions.caCertificates = {};
                        SC_TEST_EXPECT(connection.startClient(clientOptions));
                        SC_TEST_EXPECT(connection.close());
                        SC_TEST_EXPECT(backend.close());
                    }
                });
        }

#endif

        if (test_section("Private CA verification matrix", Execute::OnlyExplicit))
        {
#if SC_PLATFORM_WINDOWS
            const TlsBackendKind clients[] = {TlsBackendKind::Schannel, TlsBackendKind::OpenSSL3};
#elif SC_PLATFORM_APPLE
            const TlsBackendKind clients[] = {TlsBackendKind::SecureTransport};
#else
            const TlsBackendKind clients[] = {TlsBackendKind::GnuTLS, TlsBackendKind::OpenSSL3};
#endif
            enum Scenario
            {
                Accepted,
                WrongName,
                WrongRoot,
                Malformed,
                MissingIssuer,
                Expired
            };
            const Scenario   scenarios[] = {Accepted, WrongName, WrongRoot, Malformed, MissingIssuer, Expired};
            const TlsVersion versions[]  = {TlsVersion::TLS12, TlsVersion::TLS13};
            for (auto provider : clients)
                for (auto version : versions)
                {
                    if (provider == TlsBackendKind::SecureTransport and version == TlsVersion::TLS13)
                        continue;
                    const auto checkPeer = [&](TlsBackendKind peer)
                    {
                        for (auto scenario : scenarios)
                        {
                            bool exercised = false;
                            withMemoryConnections(
                                {provider, version}, {peer, version},
                                [&](TlsConnection& client, TlsConnection& server, TlsBackend& clientBackend,
                                    TlsBackend&)
                                {
                                    exercised              = true;
                                    auto options           = localhostClient(version, version);
                                    options.caCertificates = {PrivateTrustRoot, sizeof(PrivateTrustRoot) - 1};
                                    if (scenario == WrongName)
                                        options.serverName = "not-localhost.invalid";
                                    if (scenario == WrongRoot)
                                        options.caCertificates = ApiLocalhostIdentity.pemCertificateChain;
                                    if (scenario == Malformed)
                                    {
                                        char mixed[sizeof(PrivateTrustRoot)];
                                        memcpy(mixed, PrivateTrustRoot, sizeof(mixed));
                                        mixed[sizeof(mixed) - 1] = '!';
                                        options.caCertificates   = mixed;
                                        SC_TEST_EXPECT(not client.startClient(options));
                                    }
                                    else
                                    {
                                        auto        identity = localhostServer(version, version);
                                        char        chain[sizeof(PrivateTrustLeaf) + sizeof(PrivateTrustExpired) +
                                                   sizeof(PrivateTrustIssuer)];
                                        const char* leaf = scenario == Expired ? PrivateTrustExpired : PrivateTrustLeaf;
                                        const size_t size = strlen(leaf);
                                        const size_t extra =
                                            scenario == MissingIssuer ? 0 : sizeof(PrivateTrustIssuer) - 1;
                                        memcpy(chain, leaf, size);
                                        memcpy(chain + size, PrivateTrustIssuer, extra);
                                        identity.certificate.pemCertificateChain = {chain, size + extra};
                                        SC_TEST_EXPECT(server.startServer(identity));
                                        SC_TEST_EXPECT(client.startClient(options));
                                        char         encrypted[16384];
                                        const Result result = completeMemoryBIOHandshake(client, server, encrypted);
                                        if (scenario == Accepted)
                                        {
                                            SC_TEST_EXPECT(result);
                                            SC_TEST_EXPECT(client.getState() == TlsConnectionState::Connected);
                                        }
                                        else
                                        {
                                            auto expected = TlsError::ConnectionSchannelPeerCertificateNotTrusted;
                                            if (scenario == WrongName)
                                                expected = TlsError::ConnectionSchannelPeerCertificateNameMismatch;
                                            if (scenario == Expired)
                                                expected = TlsError::ConnectionSchannelPeerCertificateExpired;
                                            SC_TEST_EXPECT(not result);
                                            SC_TEST_EXPECT(client.getState() == TlsConnectionState::Error);
                                            if (provider == TlsBackendKind::Schannel)
                                            {
                                                SC_TEST_EXPECT(result.isError(TlsResultCategory, expected));
                                                size_t count = 0;
                                                SC_TEST_EXPECT(client.produceEncrypted(encrypted, count) and
                                                               count == 0);
                                                (void)client.producePlaintext(encrypted, count);
                                                SC_TEST_EXPECT(count == 0);
                                                SC_TEST_EXPECT(client.close());
                                                SC_TEST_EXPECT(client.init(clientBackend));
                                                SC_TEST_EXPECT(client.getState() == TlsConnectionState::Idle);
                                            }
                                        }
                                    }
                                    closeMemoryConnections(client, server);
                                });
                            SC_TEST_EXPECT(exercised);
                        }
                    };
                    checkPeer(provider == TlsBackendKind::Schannel ? TlsBackendKind::OpenSSL3 : provider);
#if SC_PLATFORM_LINUX
                    checkPeer(provider == TlsBackendKind::OpenSSL3 ? TlsBackendKind::GnuTLS : TlsBackendKind::OpenSSL3);
#endif
                }
        }

#if SC_PLATFORM_WINDOWS
        if (test_section("Windows explicit OpenSSL3 runtime", Execute::OnlyExplicit))
        {
            TlsBackend        backend;
            TlsBackendOptions options;
            options.backend        = TlsBackendKind::OpenSSL3;
            options.minimumVersion = TlsVersion::TLS13;
            options.requireServer  = true;
            SC_TEST_EXPECT(backend.init(options));
            SC_TEST_EXPECT(backend.getKind() == TlsBackendKind::OpenSSL3);
            SC_TEST_EXPECT(backend.close());
            SC_TEST_EXPECT(backend.init({}));
            SC_TEST_EXPECT(backend.getKind() == TlsBackendKind::Schannel);
            SC_TEST_EXPECT(backend.close());
        }

        if (test_section("Windows missing OpenSSL3 runtime", Execute::OnlyExplicit))
        {
            TlsBackend backend;
            SC_TEST_EXPECT(not backend.init({TlsBackendKind::OpenSSL3}));
            SC_TEST_EXPECT(not backend.isInitialized());
            SC_TEST_EXPECT(backend.init({}));
            SC_TEST_EXPECT(backend.getKind() == TlsBackendKind::Schannel);
            SC_TEST_EXPECT(backend.close());
        }
#endif
        if (test_section("OpenSSL3 verified client requires server name"))
        {
            checkVerifiedClientRequiresServerName(TlsBackendKind::OpenSSL3);
        }

        if (test_section("OpenSSL3 boundary mutation corpus", Execute::OnlyExplicit))
        {
            runTlsTestSection(
                [&]
                {
                    static constexpr uint32_t seeds[] = {0x00000001u, 0x00000002u, 0x00000003u, 0x00000005u,
                                                         0x00000008u, 0x0000000du, 0x00000015u, 0x00000022u,
                                                         0x12345678u, 0x31415926u, 0x5a5a5a5au, 0x7fffffffu,
                                                         0x80000000u, 0xa5a5a5a5u, 0xdeadbeefu, 0xffffffffu};
                    for (uint32_t seed : seeds)
                    {
                        SC_TEST_EXPECT(runOpenSSLBoundaryMutationSeed(seed));
                    }
                });
        }

        if (test_section("OpenSSL3 server selects SNI certificate"))
        {
            withMemoryConnections(
                {TlsBackendKind::OpenSSL3}, {TlsBackendKind::OpenSSL3},
                [&](TlsConnection& client, TlsConnection& server, TlsBackend&, TlsBackend&)
                {
                    TlsServerNameCertificate namedCertificates[1];
                    namedCertificates[0].serverName  = "API.LOCALHOST";
                    namedCertificates[0].certificate = ApiLocalhostIdentity;

                    TlsClientOptions clientOptions;
                    clientOptions.serverName     = "api.localhost";
                    clientOptions.verifyMode     = TlsVerifyMode::VerifyPeer;
                    clientOptions.caCertificates = {ApiLocalhostCertificate, sizeof(ApiLocalhostCertificate) - 1};

                    TlsServerOptions serverOptions;
                    serverOptions.certificate            = LocalhostIdentity;
                    serverOptions.serverNameCertificates = namedCertificates;

                    SC_TEST_EXPECT(server.startServer(serverOptions));
                    SC_TEST_EXPECT(client.startClient(clientOptions));

                    char encryptedStorage[16384];
                    SC_TEST_EXPECT(
                        completeMemoryBIOHandshake(client, server, {encryptedStorage, sizeof(encryptedStorage)}));
                    SC_TEST_EXPECT(client.getInfo().negotiatedVersion != TlsVersion::Unknown);
                    SC_TEST_EXPECT(server.getInfo().negotiatedVersion != TlsVersion::Unknown);
                    closeMemoryConnections(client, server);
                });
        }

        if (test_section("OpenSSL3 client and server complete mutual TLS handshake"))
        {
            checkMutualTls(TlsBackendKind::OpenSSL3, true);
        }

        if (test_section("OpenSSL3 mutual TLS fails without client certificate"))
        {
            checkMutualTls(TlsBackendKind::OpenSSL3, false);
        }

        if (test_section("OpenSSL3 client pump starts handshake"))
        {
            checkClientPumpStarts(TlsBackendKind::OpenSSL3);
        }

        if (test_section("OpenSSL3 client and server complete memory BIO handshake"))
        {
            withMemoryConnections(
                {TlsBackendKind::OpenSSL3}, {TlsBackendKind::OpenSSL3},
                [&](TlsConnection& client, TlsConnection& server, TlsBackend& clientBackend, TlsBackend& serverBackend)
                {
                    StringSpan clientProtocols[] = {"http/1.1", "h2"};
                    StringSpan serverProtocols[] = {"h2", "http/1.1"};

                    TlsClientOptions clientOptions;
                    clientOptions.serverName     = "localhost";
                    clientOptions.maximumVersion = TlsVersion::TLS12;
                    clientOptions.verifyMode     = TlsVerifyMode::VerifyPeer;
                    clientOptions.caCertificates = {TestCertificate, sizeof(TestCertificate) - 1};
                    clientOptions.alpnProtocols  = clientProtocols;

                    char certificateChain[(sizeof(TestCertificate) - 1) * 2];
                    fillRepeatedCertificateChain(certificateChain);

                    TlsServerOptions serverOptions;
                    serverOptions.maximumVersion                  = TlsVersion::TLS12;
                    serverOptions.certificate.pemCertificateChain = {certificateChain, sizeof(certificateChain)};
                    serverOptions.certificate.pemPrivateKey       = {TestPrivateKey, sizeof(TestPrivateKey) - 1};
                    serverOptions.alpnProtocols                   = serverProtocols;

                    TlsServerOptions encryptedServerOptions          = serverOptions;
                    encryptedServerOptions.certificate.pemPrivateKey = {TestEncryptedPrivateKey,
                                                                        sizeof(TestEncryptedPrivateKey) - 1};
                    SC_TEST_EXPECT(server.startServer(encryptedServerOptions) ==
                                   Result::Error(TlsResultCategory, TlsError::ConnectionOpenSSLPrivateKeyParseFailed));
                    SC_TEST_EXPECT(server.getState() == TlsConnectionState::Error);
                    SC_TEST_EXPECT(server.close());
                    SC_TEST_EXPECT(server.init(serverBackend));

                    TlsClientOptions encryptedClientOptions = clientOptions;
                    encryptedClientOptions.certificate      = encryptedServerOptions.certificate;
                    SC_TEST_EXPECT(client.startClient(encryptedClientOptions) ==
                                   Result::Error(TlsResultCategory, TlsError::ConnectionOpenSSLPrivateKeyParseFailed));
                    SC_TEST_EXPECT(client.getState() == TlsConnectionState::Error);
                    SC_TEST_EXPECT(client.close());
                    SC_TEST_EXPECT(client.init(clientBackend));

                    auto leaveUnrelatedProviderError = [&]() -> Result
                    {
                        TlsConnection rejected;
                        SC_TRY(rejected.init(serverBackend));
                        TlsServerOptions invalidOptions          = serverOptions;
                        invalidOptions.certificate.pemPrivateKey = {"invalid private key", 19};
                        const Result failure                     = rejected.startServer(invalidOptions);
                        SC_TRY(rejected.close());
                        return Result(failure == Result::Error(TlsResultCategory,
                                                               TlsError::ConnectionOpenSSLPrivateKeyParseFailed));
                    };

                    SC_TEST_EXPECT(server.startServer(serverOptions));
                    SC_TEST_EXPECT(client.startClient(clientOptions));

                    char encryptedStorage[16384];
                    for (int idx = 0; idx < 32; ++idx)
                    {
                        SC_TEST_EXPECT(leaveUnrelatedProviderError());
                        SC_TEST_EXPECT(transferEncrypted(client, server, {encryptedStorage, sizeof(encryptedStorage)}));
                        SC_TEST_EXPECT(leaveUnrelatedProviderError());
                        SC_TEST_EXPECT(transferEncrypted(server, client, {encryptedStorage, sizeof(encryptedStorage)}));
                        if (client.getState() == TlsConnectionState::Connected and
                            server.getState() == TlsConnectionState::Connected)
                        {
                            break;
                        }
                    }
                    SC_TEST_EXPECT(client.getState() == TlsConnectionState::Connected);
                    SC_TEST_EXPECT(server.getState() == TlsConnectionState::Connected);
                    SC_TEST_EXPECT(client.getInfo().negotiatedVersion == TlsVersion::TLS12);
                    SC_TEST_EXPECT(server.getInfo().negotiatedVersion == TlsVersion::TLS12);
                    SC_TEST_EXPECT(not client.getInfo().cipherName.isEmpty());
                    SC_TEST_EXPECT(client.getInfo().applicationProtocol == "h2");
                    SC_TEST_EXPECT(server.getInfo().applicationProtocol == "h2");

                    const char payload[] = "PING";
                    size_t     consumed  = 0;
                    SC_TEST_EXPECT(leaveUnrelatedProviderError());
                    SC_TEST_EXPECT(client.consumePlaintext({payload, sizeof(payload) - 1}, consumed));
                    SC_TEST_EXPECT(consumed == sizeof(payload) - 1);
                    SC_TEST_EXPECT(transferEncrypted(client, server, {encryptedStorage, sizeof(encryptedStorage)}));

                    char   plaintextStorage[16];
                    size_t produced = 0;
                    SC_TEST_EXPECT(leaveUnrelatedProviderError());
                    SC_TEST_EXPECT(server.producePlaintext({plaintextStorage, sizeof(plaintextStorage)}, produced));
                    SC_TEST_EXPECT(bytesEqual({plaintextStorage, produced}, {payload, sizeof(payload) - 1}));
                    SC_TEST_EXPECT(leaveUnrelatedProviderError());
                    SC_TEST_EXPECT(server.producePlaintext({plaintextStorage, sizeof(plaintextStorage)}, produced));
                    SC_TEST_EXPECT(produced == 0);
                    SC_TEST_EXPECT(server.getState() == TlsConnectionState::Connected);

                    bool closeNotifyComplete = false;
                    SC_TEST_EXPECT(leaveUnrelatedProviderError());
                    SC_TEST_EXPECT(client.closeNotify(closeNotifyComplete));
                    SC_TEST_EXPECT(closeNotifyComplete);
                    SC_TEST_EXPECT(client.getState() == TlsConnectionState::Closing);

                    const char response[] = "HTTP/1.1 200 OK\r\n"
                                            "Content-Length: 4\r\n"
                                            "Connection: close\r\n"
                                            "\r\n"
                                            "PONG";
                    consumed              = 0;
                    SC_TEST_EXPECT(server.consumePlaintext({response, sizeof(response) - 1}, consumed));
                    SC_TEST_EXPECT(consumed == sizeof(response) - 1);
                    SC_TEST_EXPECT(transferEncrypted(server, client, {encryptedStorage, sizeof(encryptedStorage)}));

                    char   responseStorage[128];
                    size_t responseProduced = 0;
                    SC_TEST_EXPECT(
                        client.producePlaintext({responseStorage, sizeof(responseStorage)}, responseProduced));
                    SC_TEST_EXPECT(parseHttpOkResponse({responseStorage, responseProduced}, {"PONG", 4}));

                    SC_TEST_EXPECT(transferEncrypted(client, server, {encryptedStorage, sizeof(encryptedStorage)}));
                    produced = 123;
                    SC_TEST_EXPECT(server.producePlaintext({plaintextStorage, sizeof(plaintextStorage)}, produced));
                    SC_TEST_EXPECT(produced == 0);
                    SC_TEST_EXPECT(server.hasReceivedCloseNotify());
                    SC_TEST_EXPECT(server.getState() == TlsConnectionState::Closing);
                    closeMemoryConnections(client, server);
                });
        }

        if (test_section("OpenSSL3 client rejects untrusted memory BIO server"))
        {
            withMemoryConnections({TlsBackendKind::OpenSSL3}, {TlsBackendKind::OpenSSL3},
                                  [&](TlsConnection& client, TlsConnection& server, TlsBackend&, TlsBackend&)
                                  {
                                      TlsClientOptions clientOptions;
                                      clientOptions.serverName     = "localhost";
                                      clientOptions.maximumVersion = TlsVersion::TLS12;
                                      clientOptions.verifyMode     = TlsVerifyMode::VerifyPeer;

                                      TlsServerOptions serverOptions;
                                      serverOptions.maximumVersion = TlsVersion::TLS12;
                                      serverOptions.certificate    = LocalhostIdentity;

                                      SC_TEST_EXPECT(server.startServer(serverOptions));
                                      SC_TEST_EXPECT(client.startClient(clientOptions));

                                      bool rejected = false;
                                      char encryptedStorage[16384];
                                      for (int idx = 0; idx < 32; ++idx)
                                      {
                                          Result clientToServer = transferEncrypted(
                                              client, server, {encryptedStorage, sizeof(encryptedStorage)});
                                          Result serverToClient = transferEncrypted(
                                              server, client, {encryptedStorage, sizeof(encryptedStorage)});
                                          if (not clientToServer or not serverToClient)
                                          {
                                              rejected = true;
                                              break;
                                          }
                                          if (client.getState() == TlsConnectionState::Connected or
                                              server.getState() == TlsConnectionState::Connected)
                                          {
                                              break;
                                          }
                                      }
                                      SC_TEST_EXPECT(rejected);
                                      SC_TEST_EXPECT(client.getState() == TlsConnectionState::Error);
                                      closeMemoryConnections(client, server);
                                  });
        }

        if (test_section("OpenSSL3 rejects a trusted server with the wrong hostname"))
        {
            withMemoryConnections({TlsBackendKind::OpenSSL3}, {TlsBackendKind::OpenSSL3},
                                  [&](TlsConnection& client, TlsConnection& server, TlsBackend&, TlsBackend&)
                                  {
                                      auto options        = localhostClient(TlsVersion::TLS13, TlsVersion::TLS13);
                                      options.serverName  = "not-localhost.invalid";
                                      const auto identity = localhostServer(TlsVersion::TLS13, TlsVersion::TLS13);
                                      SC_TEST_EXPECT(server.startServer(identity));
                                      SC_TEST_EXPECT(client.startClient(options));
                                      char encrypted[16384];
                                      SC_TEST_EXPECT(not completeMemoryBIOHandshake(client, server, encrypted));
                                      SC_TEST_EXPECT(client.getState() == TlsConnectionState::Error);
                                      closeMemoryConnections(client, server);
                                  });
        }

        if (test_section("OpenSSL3 client and server negotiate TLS 1.3"))
        {
            withMemoryConnections(
                {TlsBackendKind::OpenSSL3, TlsVersion::TLS13}, {TlsBackendKind::OpenSSL3, TlsVersion::TLS13},
                [&](TlsConnection& client, TlsConnection& server, TlsBackend&, TlsBackend&)
                {
                    TlsClientOptions clientOptions;
                    clientOptions.serverName     = "localhost";
                    clientOptions.minimumVersion = TlsVersion::TLS13;
                    clientOptions.verifyMode     = TlsVerifyMode::VerifyPeer;
                    clientOptions.caCertificates = {TestCertificate, sizeof(TestCertificate) - 1};

                    TlsServerOptions serverOptions;
                    serverOptions.minimumVersion = TlsVersion::TLS13;
                    serverOptions.certificate    = LocalhostIdentity;

                    SC_TEST_EXPECT(server.startServer(serverOptions));
                    SC_TEST_EXPECT(client.startClient(clientOptions));

                    char encryptedStorage[16384];
                    for (int idx = 0; idx < 32; ++idx)
                    {
                        SC_TEST_EXPECT(transferEncrypted(client, server, {encryptedStorage, sizeof(encryptedStorage)}));
                        SC_TEST_EXPECT(transferEncrypted(server, client, {encryptedStorage, sizeof(encryptedStorage)}));
                        if (client.getState() == TlsConnectionState::Connected and
                            server.getState() == TlsConnectionState::Connected)
                        {
                            break;
                        }
                    }
                    SC_TEST_EXPECT(client.getState() == TlsConnectionState::Connected);
                    SC_TEST_EXPECT(server.getState() == TlsConnectionState::Connected);
                    SC_TEST_EXPECT(client.getInfo().negotiatedVersion == TlsVersion::TLS13);
                    SC_TEST_EXPECT(server.getInfo().negotiatedVersion == TlsVersion::TLS13);
                    closeMemoryConnections(client, server);
                });
        }

        if (test_section("OpenSSL3 client and server complete socket handshake"))
        {
            runTlsTestSection(
                [&]
                {
                    TlsBackendOptions backendOptions;
                    backendOptions.backend = TlsBackendKind::OpenSSL3;

                    TlsBackend probeBackend;
                    Result     probeBackendResult = probeBackend.init(backendOptions);
                    if (probeBackendResult)
                    {
                        SC_TEST_EXPECT(probeBackend.close());

                        const uint16_t tcpPort       = report.mapPort(9050);
                        StringSpan     serverAddress = "::1";

                        TlsSocketServerFixture fixture;
                        SC_TEST_EXPECT(fixture.start(serverAddress, tcpPort, SC_NATIVE_STR("TlsSocketServer")));

                        SocketDescriptor clientSocket;
                        SC_TEST_EXPECT(clientSocket.create(fixture.family));
                        SocketClient socket(clientSocket);
                        SC_TEST_EXPECT(socket.connect(serverAddress, tcpPort));

                        TlsBackend clientBackend;
                        SC_TEST_EXPECT(clientBackend.init(backendOptions));

                        TlsConnection client;
                        SC_TEST_EXPECT(client.init(clientBackend));

                        TlsClientOptions clientOptions;
                        clientOptions.serverName     = "localhost";
                        clientOptions.maximumVersion = TlsVersion::TLS12;
                        clientOptions.verifyMode     = TlsVerifyMode::VerifyPeer;
                        clientOptions.caCertificates = {TestCertificate, sizeof(TestCertificate) - 1};
                        SC_TEST_EXPECT(client.startClient(clientOptions));

                        char   encryptedStorage[16384];
                        char   responseStorage[256];
                        size_t responseSize  = 0;
                        bool   requestQueued = false;
                        for (int idx = 0; idx < 200; ++idx)
                        {
                            SC_TEST_EXPECT(
                                writeProducedEncrypted(client, socket, {encryptedStorage, sizeof(encryptedStorage)}));

                            if (client.getState() == TlsConnectionState::Connected and not requestQueued)
                            {
                                const char request[] = "GET / HTTP/1.1\r\n"
                                                       "Host: localhost\r\n"
                                                       "Connection: close\r\n"
                                                       "\r\n";
                                size_t     consumed  = 0;
                                SC_TEST_EXPECT(client.consumePlaintext({request, sizeof(request) - 1}, consumed));
                                SC_TEST_EXPECT(consumed == sizeof(request) - 1);
                                requestQueued = true;
                                SC_TEST_EXPECT(writeProducedEncrypted(client, socket,
                                                                      {encryptedStorage, sizeof(encryptedStorage)}));
                            }

                            bool readBytes = false;
                            SC_TEST_EXPECT(readEncryptedFromSocket(
                                socket, client, {encryptedStorage, sizeof(encryptedStorage)}, 20, readBytes));

                            if (client.getState() == TlsConnectionState::Connected and
                                responseSize < sizeof(responseStorage))
                            {
                                size_t produced = 0;
                                SC_TEST_EXPECT(client.producePlaintext(
                                    {responseStorage + responseSize, sizeof(responseStorage) - responseSize},
                                    produced));
                                responseSize += produced;
                                if (responseSize > 0)
                                {
                                    break;
                                }
                            }
                            if (not readBytes)
                            {
                                Thread::Sleep(1);
                            }
                        }

                        SC_TEST_EXPECT(requestQueued);
                        SC_TEST_EXPECT(responseSize > 0);
                        SC_TEST_EXPECT(parseHttpOkResponse({responseStorage, responseSize}, {"SOCKET", 6}));

                        SC_TEST_EXPECT(client.close());
                        SC_TEST_EXPECT(clientSocket.close());
                        SC_TEST_EXPECT(fixture.thread.join());
                        SC_TEST_EXPECT(fixture.result);
                        SC_TEST_EXPECT(fixture.server.close());
                        SC_TEST_EXPECT(clientBackend.close());
                    }
                    else
                    {
                        SC_TEST_EXPECT(not probeBackend.isInitialized());
                    }
                });
        }

        if (test_section("OpenSSL3 HttpAsyncClient transport hook"))
        {
            runTlsTestSection(
                [&]
                {
                    TlsBackendOptions backendOptions;
                    backendOptions.backend = TlsBackendKind::OpenSSL3;

                    TlsBackend probeBackend;
                    Result     probeBackendResult = probeBackend.init(backendOptions);
                    if (probeBackendResult)
                    {
                        SC_TEST_EXPECT(probeBackend.close());

                        const uint16_t tcpPort       = report.mapPort(9051);
                        StringSpan     serverAddress = "127.0.0.1";

                        TlsSocketServerFixture fixture;
                        SC_TEST_EXPECT(fixture.start(serverAddress, tcpPort, SC_NATIVE_STR("TlsHttpSocketServer")));

                        AsyncEventLoop          loop;
                        AsyncEventLoop::Options loopOptions;
#if SC_PLATFORM_LINUX
                        loopOptions.apiType = AsyncEventLoop::Options::ApiType::ForceUseEpoll;
#endif
                        SC_TEST_EXPECT(loop.create(loopOptions));

                        TlsBackend clientBackend;
                        SC_TEST_EXPECT(clientBackend.init(backendOptions));

                        using ClientConnection = HttpAsyncClientConnection<4, 6, 8 * 1024, 8 * 1024>;
                        ClientConnection clientStorage;
                        HttpAsyncClient  client;
                        SC_TEST_EXPECT(client.init(clientStorage));

                        TlsAsyncTransport          transport;
                        TlsAsyncTransportStorage<> transportStorage;
                        char                       bodyStorage[64];
                        TlsHttpBodyCollector       collector;
                        collector.storage = {bodyStorage, sizeof(bodyStorage)};

                        struct Context
                        {
                            TlsBackend*                 backend   = nullptr;
                            TlsAsyncTransport*          transport = nullptr;
                            TlsAsyncTransportStorage<>* storage   = nullptr;

                            SC::Function<void(Result)> complete;

                            Result tlsResult = Result(true);

                            bool setupCalled = false;

                            Result onSetup(HttpAsyncClientTransportSetup& setup)
                            {
                                setupCalled = true;

                                SC_TRY(setup.connection != nullptr);
                                SC_TRY(setup.eventLoop != nullptr);
                                SC_TRY(setup.url != nullptr);
                                SC_TRY(setup.url->protocol == "https");
                                SC_TRY(setup.nativeSocket != SocketDescriptor::Invalid);
                                SC_TRY(setup.complete.isValid());

                                TlsAsyncTransportOptions transportOptions;
                                transportOptions.sendCloseNotifyOnWritableEnd = false;

                                SC_TRY(transport->init(*backend, setup.connection->readableSocketStream,
                                                       setup.connection->writableSocketStream,
                                                       setup.connection->buffersPool, storage->queues(),
                                                       transportOptions));
                                setup.connection->setTransportStreams(transport->readable(), transport->writable());

                                complete = SC::move(setup.complete);

                                transport->onConnected.bind<Context, &Context::onConnected>(*this);
                                transport->onError.bind<Context, &Context::onError>(*this);

                                TlsClientOptions options;
                                options.serverName     = "localhost";
                                options.maximumVersion = TlsVersion::TLS12;
                                options.verifyMode     = TlsVerifyMode::VerifyPeer;
                                options.caCertificates = {TestCertificate, sizeof(TestCertificate) - 1};
                                return transport->startClient(options);
                            }

                            void onConnected()
                            {
                                if (complete.isValid())
                                {
                                    complete(Result(true));
                                }
                            }

                            void onError(Result result)
                            {
                                tlsResult = result;
                                if (complete.isValid())
                                {
                                    complete(result);
                                }
                            }
                        } context;

                        context.backend   = &clientBackend;
                        context.transport = &transport;
                        context.storage   = &transportStorage;

                        SC_TEST_EXPECT(
                            client.setTransportSetup({[&context](HttpAsyncClientTransportSetup& setup) -> Result
                                                      { return context.onSetup(setup); }}));

                        client.onResponse = [&](HttpAsyncClientResponse& response)
                        {
                            SC_TEST_EXPECT(response.getParser().statusCode == 200);
                            collector.attach(response);
                        };
                        client.onError = [&](Result result) { SC_TEST_EXPECT(result); };

                        AsyncLoopTimeout timeout;
                        timeout.callback = [](AsyncLoopTimeout::Result&)
                        { SC_TESTING_ASSERT_RELEASE("TlsTest: HttpAsyncClient transport hook timed out" && false); };
                        SC_TEST_EXPECT(timeout.start(loop, TimeMs{2000}));
                        loop.excludeFromActiveCount(timeout);

                        String url = StringEncoding::Ascii;
                        SC_TEST_EXPECT(StringBuilder::format(url, "https://127.0.0.1:{}/", tcpPort));
                        SC_TEST_EXPECT(client.get(loop, url.view()));
                        SC_TEST_EXPECT(loop.run());

                        SC_TEST_EXPECT(context.setupCalled);
                        SC_TEST_EXPECT(context.tlsResult);
                        SC_TEST_EXPECT(collector.valid);
                        SC_TEST_EXPECT(collector.ended);
                        SC_TEST_EXPECT(bytesEqual(collector.view(), {"SOCKET", 6}));

                        SC_TEST_EXPECT(transport.close());
                        SC_TEST_EXPECT(client.close());
                        SC_TEST_EXPECT(fixture.thread.join());
                        SC_TEST_EXPECT(fixture.result);
                        SC_TEST_EXPECT(fixture.server.close());
                        SC_TEST_EXPECT(clientBackend.close());
                        SC_TEST_EXPECT(loop.close());
                    }
                    else
                    {
                        SC_TEST_EXPECT(not probeBackend.isInitialized());
                    }
                });
        }

        if (test_section("OpenSSL3 handshake final output needs a buffer"))
        {
            withMemoryConnections(
                {TlsBackendKind::OpenSSL3}, {TlsBackendKind::OpenSSL3},
                [&](TlsConnection& client, TlsConnection& server, TlsBackend&, TlsBackend&)
                {
                    TlsTestEncryptedStreams streams{false};
                    SC_TEST_EXPECT(streams.init());
                    TlsAsyncHandshakePump  pump;
                    TlsHandshakePumpEvents events;
                    pump.onConnected.bind<TlsHandshakePumpEvents, &TlsHandshakePumpEvents::onConnected>(events);
                    pump.onError.bind<TlsHandshakePumpEvents, &TlsHandshakePumpEvents::onError>(events);
                    SC_TEST_EXPECT(pump.init(client, streams.input, streams.output));
                    SC_TEST_EXPECT(server.startServer(localhostServer(TlsVersion::TLS13, TlsVersion::TLS13)));
                    SC_TEST_EXPECT(pump.startClient(localhostClient(TlsVersion::TLS13, TlsVersion::TLS13)));
                    size_t consumed = 0;
                    SC_TEST_EXPECT(server.consumeEncrypted(streams.output.pending(), consumed));
                    SC_TEST_EXPECT(consumed == streams.output.pending().sizeInBytes());
                    streams.output.markPendingDelivered();
                    char   flight[4096];
                    size_t produced = 0;
                    SC_TEST_EXPECT(server.produceEncrypted(flight, produced) and produced > 0);

                    // The encrypted input event holds the twelfth and last buffer.
                    AsyncBufferView::ID reserved[11];
                    Span<char>          bytes;
                    for (auto& id : reserved)
                        SC_TEST_EXPECT(streams.buffers.pool.requestNewBuffer(1, id, bytes));
                    SC_TEST_EXPECT(streams.input.emitEncrypted({flight, produced}));
                    for (auto id : reserved)
                        streams.buffers.pool.unrefBuffer(id);
                    SC_TEST_EXPECT(client.getState() == TlsConnectionState::Connected);
                    SC_TEST_EXPECT(events.connected == 0 and not pump.isConnected());
                    SC_TEST_EXPECT(
                        events.errors == 1 and
                        events.lastError.isError(AsyncStreamsResultCategory, AsyncStreamsError::NoReusableBuffer));
                    SC_TEST_EXPECT(streams.output.pending().empty());
                    SC_TEST_EXPECT(pump.close());
                    closeMemoryConnections(client, server);
                });
        }

        if (test_section("OpenSSL3 async handshake pump"))
        {
            withMemoryConnections(
                {TlsBackendKind::OpenSSL3}, {TlsBackendKind::OpenSSL3},
                [&](TlsConnection& client, TlsConnection& server, TlsBackend&, TlsBackend&)
                {
                    const auto clientOptions =
                        localhostClient(TlsVersion::TLS12, TlsVersion::TLS12, TlsVerifyMode::VerifyPeer);
                    const auto serverOptions = localhostServer(TlsVersion::TLS12, TlsVersion::TLS12);

                    TlsTestEncryptedStreams clientStreams{false};
                    TlsTestEncryptedStreams serverStreams{true};
                    SC_TEST_EXPECT(clientStreams.init());
                    SC_TEST_EXPECT(serverStreams.init());

                    auto& clientInput  = clientStreams.input;
                    auto& serverInput  = serverStreams.input;
                    auto& clientOutput = clientStreams.output;
                    auto& serverOutput = serverStreams.output;

                    TlsAsyncHandshakePump  clientPump;
                    TlsAsyncHandshakePump  serverPump;
                    TlsHandshakePumpEvents clientEvents;
                    TlsHandshakePumpEvents serverEvents;
                    clientPump.onConnected.bind<TlsHandshakePumpEvents, &TlsHandshakePumpEvents::onConnected>(
                        clientEvents);
                    serverPump.onConnected.bind<TlsHandshakePumpEvents, &TlsHandshakePumpEvents::onConnected>(
                        serverEvents);
                    clientPump.onError.bind<TlsHandshakePumpEvents, &TlsHandshakePumpEvents::onError>(clientEvents);
                    serverPump.onError.bind<TlsHandshakePumpEvents, &TlsHandshakePumpEvents::onError>(serverEvents);

                    SC_TEST_EXPECT(clientPump.init(client, clientInput, clientOutput));
                    SC_TEST_EXPECT(serverPump.init(server, serverInput, serverOutput));
                    SC_TEST_EXPECT(serverPump.startServer(serverOptions));
                    SC_TEST_EXPECT(clientPump.startClient(clientOptions));

                    for (int idx = 0; idx < 32; ++idx)
                    {
                        SC_TEST_EXPECT(deliverPendingTlsHandshake(clientOutput, serverInput));
                        SC_TEST_EXPECT(deliverPendingTlsHandshake(serverOutput, clientInput));
                        if (clientPump.isConnected() and serverPump.isConnected())
                        {
                            break;
                        }
                    }

                    SC_TEST_EXPECT(clientPump.isConnected());
                    SC_TEST_EXPECT(serverPump.isConnected());
                    SC_TEST_EXPECT(clientEvents.connected == 1);
                    SC_TEST_EXPECT(serverEvents.connected == 1);
                    SC_TEST_EXPECT(clientEvents.errors == 0);
                    SC_TEST_EXPECT(serverEvents.errors == 0);
                    SC_TEST_EXPECT(clientOutput.valid);
                    SC_TEST_EXPECT(serverOutput.valid);
                    SC_TEST_EXPECT(client.getInfo().negotiatedVersion == TlsVersion::TLS12);
                    SC_TEST_EXPECT(server.getInfo().negotiatedVersion == TlsVersion::TLS12);

                    SC_TEST_EXPECT(clientPump.close());
                    SC_TEST_EXPECT(serverPump.close());
                    closeMemoryConnections(client, server);
                });
        }

        if (test_section("OpenSSL3 async stream record adapters"))
        {
            withMemoryConnections(
                {TlsBackendKind::OpenSSL3}, {TlsBackendKind::OpenSSL3},
                [&](TlsConnection& client, TlsConnection& server, TlsBackend&, TlsBackend&)
                {
                    const auto clientOptions =
                        localhostClient(TlsVersion::TLS12, TlsVersion::TLS12, TlsVerifyMode::VerifyPeer);
                    const auto serverOptions = localhostServer(TlsVersion::TLS12, TlsVersion::TLS12);

                    SC_TEST_EXPECT(server.startServer(serverOptions));
                    SC_TEST_EXPECT(client.startClient(clientOptions));

                    char encryptedStorage[16384];
                    SC_TEST_EXPECT(
                        completeMemoryBIOHandshake(client, server, {encryptedStorage, sizeof(encryptedStorage)}));

                    TlsTestBufferPool<4, 4096, 8> decryptBuffers;
                    SC_TEST_EXPECT(decryptBuffers.init());

                    TlsAsyncDecryptStream        decryptStream;
                    AsyncReadableStream::Request decryptReadQueue[4];
                    AsyncWritableStream::Request decryptWriteQueue[4];
                    char                         decryptedStorage[64];
                    FixedTlsCollector            decryptedCollector;
                    decryptedCollector.stream  = &decryptStream;
                    decryptedCollector.storage = {decryptedStorage, sizeof(decryptedStorage)};
                    SC_TEST_EXPECT(
                        decryptStream.init(decryptBuffers.pool, client, decryptReadQueue, decryptWriteQueue));
                    SC_TEST_EXPECT((decryptStream.eventData.addListener<FixedTlsCollector, &FixedTlsCollector::onData>(
                        decryptedCollector)));
                    SC_TEST_EXPECT(decryptStream.AsyncReadableStream::start());

                    const char serverMessage[] = "STREAM";
                    size_t     consumed        = 0;
                    SC_TEST_EXPECT(server.consumePlaintext({serverMessage, sizeof(serverMessage) - 1}, consumed));
                    SC_TEST_EXPECT(consumed == sizeof(serverMessage) - 1);

                    size_t encryptedProduced = 0;
                    SC_TEST_EXPECT(
                        server.produceEncrypted({encryptedStorage, sizeof(encryptedStorage)}, encryptedProduced));
                    SC_TEST_EXPECT(encryptedProduced > 0);
                    SC_TEST_EXPECT(decryptStream.write(
                        AsyncBufferView(SC::Span<const char>(encryptedStorage, encryptedProduced))));
                    SC_TEST_EXPECT(decryptedCollector.valid);
                    SC_TEST_EXPECT(bytesEqual(decryptedCollector.view(), {serverMessage, sizeof(serverMessage) - 1}));

                    TlsTestBufferPool<4, 4096, 8> encryptBuffers;
                    SC_TEST_EXPECT(encryptBuffers.init());

                    TlsAsyncEncryptStream        encryptStream;
                    AsyncReadableStream::Request encryptReadQueue[4];
                    AsyncWritableStream::Request encryptWriteQueue[4];
                    char                         encryptedRecordStorage[4096];
                    FixedTlsCollector            encryptedCollector;
                    encryptedCollector.stream  = &encryptStream;
                    encryptedCollector.storage = {encryptedRecordStorage, sizeof(encryptedRecordStorage)};
                    SC_TEST_EXPECT(
                        encryptStream.init(encryptBuffers.pool, client, encryptReadQueue, encryptWriteQueue));
                    SC_TEST_EXPECT((encryptStream.eventData.addListener<FixedTlsCollector, &FixedTlsCollector::onData>(
                        encryptedCollector)));
                    SC_TEST_EXPECT(encryptStream.AsyncReadableStream::start());

                    const char clientMessage[] = "CLIENT";
                    SC_TEST_EXPECT(encryptStream.write(
                        AsyncBufferView(SC::Span<const char>(clientMessage, sizeof(clientMessage) - 1))));
                    SC_TEST_EXPECT(encryptedCollector.valid);
                    SC_TEST_EXPECT(encryptedCollector.used > 0);

                    consumed = 0;
                    SC_TEST_EXPECT(server.consumeEncrypted(encryptedCollector.view(), consumed));
                    SC_TEST_EXPECT(consumed == encryptedCollector.used);

                    char   plaintextStorage[64];
                    size_t plaintextProduced = 0;
                    SC_TEST_EXPECT(
                        server.producePlaintext({plaintextStorage, sizeof(plaintextStorage)}, plaintextProduced));
                    SC_TEST_EXPECT(
                        bytesEqual({plaintextStorage, plaintextProduced}, {clientMessage, sizeof(clientMessage) - 1}));

                    TlsTestBufferPool<4, 4096, 8> closeBuffers;
                    SC_TEST_EXPECT(closeBuffers.init());

                    TlsAsyncDecryptStream        closeStream;
                    AsyncReadableStream::Request closeReadQueue[4];
                    AsyncWritableStream::Request closeWriteQueue[4];
                    SC_TEST_EXPECT(closeStream.init(closeBuffers.pool, server, closeReadQueue, closeWriteQueue));

                    const size_t closeNotifyOffset = encryptedCollector.used;
                    encryptStream.end();
                    SC_TEST_EXPECT(encryptedCollector.valid);
                    SC_TEST_EXPECT(encryptedCollector.used > closeNotifyOffset);

                    SC::Span<const char> closeNotifyBytes(encryptedCollector.storage.data() + closeNotifyOffset,
                                                          encryptedCollector.used - closeNotifyOffset);
                    SC_TEST_EXPECT(closeStream.write(AsyncBufferView(closeNotifyBytes)));
                    SC_TEST_EXPECT(closeStream.hasReceivedCloseNotify());
                    SC_TEST_EXPECT(server.getState() == TlsConnectionState::Closing);

                    bool reciprocalCloseComplete = false;
                    SC_TEST_EXPECT(server.closeNotify(reciprocalCloseComplete));
                    SC_TEST_EXPECT(reciprocalCloseComplete);
                    SC_TEST_EXPECT(server.hasSentCloseNotify());
                    SC_TEST_EXPECT(server.getState() == TlsConnectionState::Closed);
                    SC_TEST_EXPECT(transferEncrypted(server, client, encryptedStorage));

                    char   afterCloseStorage[1];
                    size_t afterCloseProduced = 1;
                    SC_TEST_EXPECT(client.producePlaintext(afterCloseStorage, afterCloseProduced));
                    SC_TEST_EXPECT(afterCloseProduced == 0);
                    SC_TEST_EXPECT(client.hasReceivedCloseNotify());
                    SC_TEST_EXPECT(client.hasSentCloseNotify());
                    SC_TEST_EXPECT(client.getState() == TlsConnectionState::Closed);

                    closeMemoryConnections(client, server);
                });
        }

        if (test_section("OpenSSL3 server rejects ALPN mismatch"))
        {
            withMemoryConnections({TlsBackendKind::OpenSSL3}, {TlsBackendKind::OpenSSL3},
                                  [&](TlsConnection& client, TlsConnection& server, TlsBackend&, TlsBackend&)
                                  {
                                      StringSpan clientProtocols[] = {"h2"};
                                      StringSpan serverProtocols[] = {"http/1.1"};

                                      TlsClientOptions clientOptions;
                                      clientOptions.serverName     = "localhost";
                                      clientOptions.maximumVersion = TlsVersion::TLS12;
                                      clientOptions.verifyMode     = TlsVerifyMode::InsecureNoVerify;
                                      clientOptions.alpnProtocols  = clientProtocols;

                                      TlsServerOptions serverOptions;
                                      serverOptions.maximumVersion = TlsVersion::TLS12;
                                      serverOptions.certificate    = LocalhostIdentity;
                                      serverOptions.alpnProtocols  = serverProtocols;

                                      SC_TEST_EXPECT(server.startServer(serverOptions));
                                      SC_TEST_EXPECT(client.startClient(clientOptions));

                                      char         encryptedStorage[16384];
                                      const Result handshake = completeMemoryBIOHandshake(
                                          client, server, {encryptedStorage, sizeof(encryptedStorage)});
                                      SC_TEST_EXPECT(not handshake);
                                      SC_TEST_EXPECT(client.getState() == TlsConnectionState::Error or
                                                     server.getState() == TlsConnectionState::Error);
                                      closeMemoryConnections(client, server);
                                  });
        }

        if (test_section("OpenSSL3 async transport adapter"))
        {
            checkOpenSSLAsyncTransport();
        }
    }
};

#undef SC_TLS_TEST_NO_INLINE

namespace SC
{
void runTlsTest(SC::TestReport& report)
{
    if (report.isTestEnabled("TlsTest"))
    {
        TlsTest test(report);
    }
}
} // namespace SC

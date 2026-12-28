// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#include "Libraries/Https/Https.h"
#include "Libraries/Common/Deferred.h"
#include "Libraries/Common/PlacementNew.h"
#include "Libraries/File/File.h"
#include "Libraries/Https/HttpsClient.h"
#include "Libraries/Https/HttpsErrorFormatter.h"
#include "Libraries/Https/HttpsServer.h"
#include "Libraries/Memory/String.h"
#include "Libraries/Process/Process.h"
#include "Libraries/Socket/Socket.h"
#include "Libraries/Strings/StringBuilder.h"
#include "Libraries/Testing/Testing.h"
#include "Libraries/Threading/Threading.h"
#include "Libraries/Time/Time.h"
#include "Libraries/Tls/Internal/TlsTestHooks.h"
#include "Tests/Libraries/Https/HttpsTestCertificate.h"
#include "Tests/Libraries/Https/HttpsTestInvalidCertificates.h"
#if SC_PLATFORM_APPLE
#include <signal.h>
#endif
#if SC_PLATFORM_WINDOWS || SC_PLATFORM_APPLE
#include "Tests/Libraries/Tls/TlsTestNativeAvailability.h"
#include "Tests/Libraries/Tls/TlsTestPkcs12.h"
#endif
#if SC_PLATFORM_WINDOWS
#include "Tests/Libraries/Tls/TlsTestBorrowedIdentity.h"
#include "Tests/Libraries/Tls/TlsTestSchannelKeys.h"
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if SC_PLATFORM_LINUX
#include <errno.h>
#endif

namespace SC
{
struct HttpsTest;

struct HttpsTestHooks
{
    static TlsConnection& connection(HttpsClientTransport& transport) { return transport.tlsTransport.getConnection(); }
};
} // namespace SC

namespace
{
static bool bytesEqual(SC::Span<const char> left, SC::Span<const char> right)
{
    return left.sizeInBytes() == right.sizeInBytes() and
           (left.empty() or ::memcmp(left.data(), right.data(), left.sizeInBytes()) == 0);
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

#if SC_PLATFORM_WINDOWS || SC_PLATFORM_APPLE || SC_PLATFORM_LINUX
static SC::Result setNativeTestIdentity(SC::HttpsServerOptions& options, SC::Span<const char> data,
                                        SC::StringSpan password)
{
#if SC_PLATFORM_WINDOWS
    if (options.backend.backend == SC::TlsBackendKind::Auto or options.backend.backend == SC::TlsBackendKind::Schannel)
    {
        static TlsTestBorrowedIdentity fixture;
        if (fixture.identity.leafCertificateDer.empty())
            SC_TRY(SC::Result::Explicit(fixture.loadLeaf()));
        options.tls.certificate              = {};
        options.tls.pkcs12Identity           = {};
        options.tls.schannelBorrowedIdentity = fixture.identity;
        return SC::Result(true);
    }
#endif
    options.tls.pkcs12Identity.data     = data;
    options.tls.pkcs12Identity.password = password;
    return SC::Result(true);
}
#endif

#if SC_PLATFORM_WINDOWS || SC_PLATFORM_APPLE
static SC::Result setDefaultNativeTestIdentity(SC::HttpsServerOptions& options, SC::Span<char> storage)
{
    SC::size_t size = 0;
    SC_TRY(decodeBase64({TestPkcs12Base64, sizeof(TestPkcs12Base64) - 1}, storage, size));
    return setNativeTestIdentity(options, {storage.data(), size}, "test");
}
#endif

static SC::Result createHttpsTestEventLoop(SC::AsyncEventLoop& loop)
{
    SC::AsyncEventLoop::Options options;
#if SC_PLATFORM_LINUX
    options.apiType = SC::AsyncEventLoop::Options::ApiType::ForceUseEpoll;
#endif
    return loop.create(options);
}

static SC::Result expectPreflightError(const SC::HttpsClientOptions& options, SC::StringSpan url, SC::Result expected)
{
    SC::AsyncEventLoop loop;
    SC_TRY(createHttpsTestEventLoop(loop));

    SC::HttpAsyncClientConnection<2, 2, 1024, 1024> clientStorage;
    SC::HttpAsyncClient                             client;
    SC_TRY(client.init(clientStorage));

    SC::HttpsClientTransport transport;
    transport.setOptions(options);
    SC_TRY(transport.init(client));

    const SC::Result request = client.get(loop, url);
    const bool       matched = resultEquals(request, expected);

    SC_TRY(client.close());
    SC_TRY(transport.close());
    SC_TRY(loop.close());
    if (not matched)
    {
        return request ? SC::Result(false) : request;
    }
    return SC::Result(true);
}

static SC::Result expectHostnamePreflightError(SC::StringSpan hostname, SC::Result expected)
{
    static constexpr char prefix[] = "https://";
    static constexpr char suffix[] = "/";
    char                  url[320];
    const SC::size_t      urlSize = sizeof(prefix) - 1 + hostname.sizeInBytes() + sizeof(suffix) - 1;
    SC_TRY(SC::Result::Explicit(urlSize < sizeof(url)));

    ::memcpy(url, prefix, sizeof(prefix) - 1);
    ::memcpy(url + sizeof(prefix) - 1, hostname.bytesWithoutTerminator(), hostname.sizeInBytes());
    ::memcpy(url + sizeof(prefix) - 1 + hostname.sizeInBytes(), suffix, sizeof(suffix));

    SC::HttpsClientOptions options;
    return expectPreflightError(options, {{url, urlSize}, true, hostname.getEncoding()}, expected);
}

static SC::Result runHttpsAuthorityMutationCorpus()
{
    struct MutationCase
    {
        SC::StringSpan hostname;
        SC::Result     expected;
    };

    const MutationCase mutations[] = {
        {"-example.com", SC::Result::Error(SC::HttpsResultCategory, SC::HttpsError::ClientTransportInvalidDNSHostname)},
        {"example-.com", SC::Result::Error(SC::HttpsResultCategory, SC::HttpsError::ClientTransportInvalidDNSHostname)},
        {"example..com", SC::Result::Error(SC::HttpsResultCategory, SC::HttpsError::ClientTransportInvalidDNSHostname)},
        {"exa_mple.com", SC::Result::Error(SC::HttpsResultCategory, SC::HttpsError::ClientTransportInvalidDNSHostname)},
        {"*.example.com",
         SC::Result::Error(SC::HttpsResultCategory, SC::HttpsError::ClientTransportWildcardHostnamesAreNotSupported)},
        {"example.com.", SC::Result::Error(SC::HttpsResultCategory,
                                           SC::HttpsError::ClientTransportTrailingDotHostnamesAreNotSupported)},
        {"127.0.0.1", SC::Result::Error(SC::HttpsResultCategory,
                                        SC::HttpsError::ClientTransportVerifiedIPv4LiteralsAreNotSupported)},
    };
    for (const MutationCase& mutation : mutations)
    {
        SC_TRY(expectHostnamePreflightError(mutation.hostname, mutation.expected));
    }

    static constexpr char unicodeHostname[] = "\xC3\xA9xample.com";
    SC_TRY(expectHostnamePreflightError(
        {{unicodeHostname, sizeof(unicodeHostname) - 1}, true, SC::StringEncoding::Utf8},
        SC::Result::Error(SC::HttpsResultCategory,
                          SC::HttpsError::ClientTransportUnicodeIDNAHostnamesAreNotSupported)));

    char oversizedLabel[68];
    ::memset(oversizedLabel, 'a', 64);
    ::memcpy(oversizedLabel + 64, ".com", 4);
    SC_TRY(expectHostnamePreflightError(
        {{oversizedLabel, sizeof(oversizedLabel)}, false, SC::StringEncoding::Ascii},
        SC::Result::Error(SC::HttpsResultCategory, SC::HttpsError::ClientTransportInvalidDNSHostname)));

    char oversizedHostname[254];
    ::memset(oversizedHostname, 'a', sizeof(oversizedHostname));
    oversizedHostname[63]  = '.';
    oversizedHostname[127] = '.';
    oversizedHostname[191] = '.';
    SC_TRY(expectHostnamePreflightError(
        {{oversizedHostname, sizeof(oversizedHostname)}, false, SC::StringEncoding::Ascii},
        SC::Result::Error(SC::HttpsResultCategory, SC::HttpsError::ClientTransportURLHostnameTooLong)));
    return SC::Result(true);
}

static SC::Result writeProducedEncrypted(SC::TlsConnection& connection, SC::SocketClient& socket,
                                         SC::Span<char> storage, SC::size_t maximumWriteSize = 0,
                                         SC::int64_t writeDeadline = 0)
{
    for (;;)
    {
        SC::size_t produced = 0;
        SC_TRY(connection.produceEncrypted(storage, produced));
        if (produced == 0)
        {
            return SC::Result(true);
        }
        SC::size_t writeOffset = 0;
        while (writeOffset < produced)
        {
            const SC::size_t remaining = produced - writeOffset;
            const SC::size_t writeSize =
                maximumWriteSize > 0 and maximumWriteSize < remaining ? maximumWriteSize : remaining;
            if (writeDeadline == 0)
            {
                SC_TRY(socket.write({storage.data() + writeOffset, writeSize}));
                writeOffset += writeSize;
            }
            else
            {
                SC_TRY(SC::Result::Explicit(SC::Time::Monotonic::now().getMonotonicMilliseconds() < writeDeadline));
                const auto result = socket.write({storage.data() + writeOffset, writeSize});
                if (result)
                    writeOffset += writeSize;
                else if (result.result.isError(SC::SocketResultCategory, SC::SocketError::IncompleteSend))
                {
                    SC_TRY(SC::Result::Explicit(result.context.actualBytes > 0 and
                                                result.context.actualBytes <= writeSize));
                    writeOffset += result.context.actualBytes;
                }
                else if (result.result.isError(SC::SocketResultCategory, SC::SocketError::WouldBlock))
                    SC::Thread::Sleep(1);
                else
                    return result.result;
            }
        }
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
    if (not result or readData.empty())
    {
        return SC::Result(true);
    }

    SC::size_t consumed = 0;
    SC_TRY(connection.consumeEncrypted(readData, consumed));
    SC_TRY(SC::Result::Explicit(consumed == readData.sizeInBytes()));
    readBytes = true;
    return SC::Result(true);
}

static bool hasCompleteHttpHeaders(SC::Span<const char> data)
{
    for (SC::size_t idx = 3; idx < data.sizeInBytes(); ++idx)
    {
        if (data[idx - 3] == '\r' and data[idx - 2] == '\n' and data[idx - 1] == '\r' and data[idx] == '\n')
        {
            return true;
        }
    }
    return false;
}

static SC::Result runOpenSSLHttpPeer(SC::SocketServer& server, SC::SocketFlags::AddressFamily family,
                                     int expectedRequests, SC::size_t maximumWriteSize = 0,
                                     SC::size_t maximumReadSize = 0, bool keepAliveSingleResponse = false,
                                     bool sendCloseNotify = false, SC::int32_t holdAfterResponsesMilliseconds = 0,
                                     bool                  truncateSingleResponse = false,
                                     SC::SocketDescriptor* alreadyAccepted = nullptr, SC::int64_t writeDeadline = 0)
{
    SC::TlsBackendOptions backendOptions;
    backendOptions.backend = SC::TlsBackendKind::OpenSSL3;

    SC::TlsBackend backend;
    SC_TRY(backend.init(backendOptions));

    SC::TlsConnection connection;
    SC_TRY(connection.init(backend));

    SC::TlsServerOptions serverOptions;
    serverOptions.maximumVersion                  = SC::TlsVersion::TLS12;
    serverOptions.certificate.pemCertificateChain = {HttpsTestCertificate, sizeof(HttpsTestCertificate) - 1};
    serverOptions.certificate.pemPrivateKey       = {HttpsTestPrivateKey, sizeof(HttpsTestPrivateKey) - 1};
    SC_TRY(connection.startServer(serverOptions));

    SC::SocketDescriptor  storage;
    SC::SocketDescriptor& acceptedSocket = alreadyAccepted == nullptr ? storage : *alreadyAccepted;
    if (alreadyAccepted == nullptr)
        SC_TRY(server.accept(family, acceptedSocket));
    SC::SocketClient socket(acceptedSocket);

    char encryptedStorage[16 * 1024];
    char plaintextStorage[512];
    char requestStorage[512];

    SC::size_t requestBytes = 0;
    int        responses    = 0;

    for (int idx = 0; idx < 400 and responses < expectedRequests; ++idx)
    {
        SC_TRY(writeProducedEncrypted(connection, socket, encryptedStorage, maximumWriteSize, writeDeadline));

        bool           readBytes   = false;
        SC::Span<char> readStorage = encryptedStorage;
        if (maximumReadSize > 0 and maximumReadSize < readStorage.sizeInBytes())
        {
            readStorage = {readStorage.data(), maximumReadSize};
        }
        SC_TRY(readEncryptedFromSocket(socket, connection, readStorage, 20, readBytes));
        SC_TRY(writeProducedEncrypted(connection, socket, encryptedStorage, maximumWriteSize, writeDeadline));

        if (connection.getState() == SC::TlsConnectionState::Connected)
        {
            for (int drain = 0; drain < 4 and responses < expectedRequests; ++drain)
            {
                SC::size_t produced = 0;
                SC_TRY(connection.producePlaintext(plaintextStorage, produced));
                if (produced == 0)
                {
                    break;
                }
                SC_TRY(SC::Result::Explicit(requestBytes + produced <= sizeof(requestStorage)));
                ::memcpy(requestStorage + requestBytes, plaintextStorage, produced);
                requestBytes += produced;

                if (hasCompleteHttpHeaders({requestStorage, requestBytes}))
                {
                    const char singleResponse[]    = "HTTP/1.1 200 OK\r\n"
                                                     "Content-Length: 6\r\n"
                                                     "Connection: close\r\n"
                                                     "\r\n"
                                                     "SOCKET";
                    const char notifiedResponse[]  = "HTTP/1.1 200 OK\r\n"
                                                     "Content-Length: 6\r\n"
                                                     "Connection: keep-alive\r\n"
                                                     "\r\n"
                                                     "SOCKET";
                    const char truncatedResponse[] = "HTTP/1.1 200 OK\r\n"
                                                     "Content-Length: 12\r\n"
                                                     "Connection: keep-alive\r\n"
                                                     "\r\n"
                                                     "SOCKET";
                    const char firstResponse[]     = "HTTP/1.1 200 OK\r\n"
                                                     "Content-Length: 5\r\n"
                                                     "Connection: keep-alive\r\n"
                                                     "\r\n"
                                                     "FIRST";
                    const char secondResponse[]    = "HTTP/1.1 200 OK\r\n"
                                                     "Content-Length: 6\r\n"
                                                     "Connection: close\r\n"
                                                     "\r\n"
                                                     "SECOND";

                    SC::Span<const char> response;
                    if (expectedRequests == 1)
                    {
                        if (truncateSingleResponse)
                        {
                            response = {truncatedResponse, sizeof(truncatedResponse) - 1};
                        }
                        else
                        {
                            response = keepAliveSingleResponse
                                           ? SC::Span<const char>{notifiedResponse, sizeof(notifiedResponse) - 1}
                                           : SC::Span<const char>{singleResponse, sizeof(singleResponse) - 1};
                        }
                    }
                    else if (responses == 0)
                    {
                        response = {firstResponse, sizeof(firstResponse) - 1};
                    }
                    else
                    {
                        response = {secondResponse, sizeof(secondResponse) - 1};
                    }

                    SC::size_t consumed = 0;
                    SC_TRY(connection.consumePlaintext(response, consumed));
                    SC_TRY(SC::Result::Explicit(consumed == response.sizeInBytes()));
                    responses++;
                    requestBytes = 0;
                    SC_TRY(
                        writeProducedEncrypted(connection, socket, encryptedStorage, maximumWriteSize, writeDeadline));
                }
            }
        }
        if (not readBytes)
        {
            SC::Thread::Sleep(1);
        }
    }

    SC_TRY(SC::Result::Explicit(responses == expectedRequests));
    if (holdAfterResponsesMilliseconds > 0)
    {
        SC::Thread::Sleep(static_cast<SC::uint32_t>(holdAfterResponsesMilliseconds));
    }
    if (sendCloseNotify)
    {
        bool complete = false;
        SC_TRY(connection.closeNotify(complete));
        SC_TRY(SC::Result::Explicit(complete));
        SC_TRY(writeProducedEncrypted(connection, socket, encryptedStorage, maximumWriteSize, writeDeadline));
    }
    SC_TRY(connection.close());
    SC_TRY(acceptedSocket.close());
    SC_TRY(backend.close());
    return SC::Result(true);
}

static SC::TlsBackendKind httpsLifecycleTestBackend()
{
#if SC_PLATFORM_WINDOWS
    return SC::TlsBackendKind::Schannel;
#elif SC_PLATFORM_APPLE
    return SC::TlsBackendKind::SecureTransport;
#else
    return SC::TlsBackendKind::OpenSSL3;
#endif
}

static SC::Result acceptAndClose(SC::SocketServer& server, SC::SocketFlags::AddressFamily family)
{
    SC::SocketDescriptor acceptedSocket;
    SC_TRY(server.accept(family, acceptedSocket));

    SC::SocketClient socket(acceptedSocket);
    char             record[16 * 1024 + 5];

    SC::size_t offset      = 0;
    const auto deadline    = SC::Time::Monotonic::now().getMonotonicMilliseconds() + 1000;
    const auto readThrough = [&](SC::size_t end) -> SC::Result
    {
        while (offset < end)
        {
            const auto remaining = deadline - SC::Time::Monotonic::now().getMonotonicMilliseconds();
            SC_TRY(SC::Result::Explicit(remaining > 0));
            SC::Span<char> received;
            SC_TRY(socket.readWithTimeout({record + offset, end - offset}, received, remaining));
            SC_TRY(SC::Result::Explicit(not received.empty()));
            offset += received.sizeInBytes();
        }
        return SC::Result(true);
    };
    SC_TRY(readThrough(5));
    SC_TRY(SC::Result::Explicit(record[0] == 0x16 and record[1] == 0x03));
    const SC::size_t payload =
        (static_cast<SC::size_t>(static_cast<SC::uint8_t>(record[3])) << 8u) | static_cast<SC::uint8_t>(record[4]);
    SC_TRY(SC::Result::Explicit(payload >= 4 and payload <= sizeof(record) - 5));
    SC_TRY(readThrough(5 + payload));
    SC_TRY(SC::Result::Explicit(record[5] == 0x01)); // ClientHello, not merely a TCP connection.
    return acceptedSocket.close();
}

static SC::Result acceptHoldAndClose(SC::SocketServer& server, SC::SocketFlags::AddressFamily family,
                                     SC::uint32_t holdMilliseconds)
{
    SC::SocketDescriptor acceptedSocket;
    SC_TRY(server.accept(family, acceptedSocket));
    SC::Thread::Sleep(holdMilliseconds);
    return acceptedSocket.close();
}

#if SC_PLATFORM_WINDOWS
static SC::Result acceptAndSendMalformedTls(SC::SocketServer& server, SC::SocketFlags::AddressFamily family)
{
    SC::SocketDescriptor acceptedSocket;
    SC_TRY(server.accept(family, acceptedSocket));
    SC::SocketClient socket(acceptedSocket);

    char           clientHelloStorage[4096];
    SC::Span<char> clientHello;
    SC_TRY(socket.readWithTimeout(clientHelloStorage, clientHello, 3000));
    SC_TRY(SC::Result::Explicit(not clientHello.empty()));

    static constexpr char malformedHandshake[] = {0x16, 0x03, 0x03, 0x00, 0x04, static_cast<char>(0xff),
                                                  0x00, 0x00, 0x00};
    SC_TRY(socket.write(malformedHandshake));
    return acceptedSocket.close();
}
#endif

struct HttpsPeerThreadParams
{
    SC::SocketDescriptor listener;
    SC::SocketServer     server{listener};

    SC::Result listen(SC::uint16_t port)
    {
        SC::SocketIPAddress address;
        SC_TRY(address.fromAddressPort("127.0.0.1", port));
        family = address.getAddressFamily();
        SC_TRY(listener.create(family));
        SC_TRY(server.bind(address));
        return server.listen(1);
    }

    SC::SocketFlags::AddressFamily family = SC::SocketFlags::AddressFamilyIPV4;

    int expectedRequests = 1;

    SC::size_t maximumWriteSize = 0;
    SC::size_t maximumReadSize  = 0;

    bool keepAliveSingleResponse = false;
    bool sendCloseNotify         = false;

    SC::int32_t holdAfterResponsesMilliseconds = 0;

    SC::Result result = SC::Result(false);
};

struct HttpsBodyCollector
{
    SC::AsyncReadableStream*     readable = nullptr;
    SC::HttpAsyncClientResponse* response = nullptr;

    SC::Span<char> storage;
    SC::size_t     used        = 0;
    bool           valid       = true;
    bool           ended       = false;
    bool           discardData = false;

    SC::Function<void(SC::HttpAsyncClientResponse&)> onEndCallback;

    SC::Result append(SC::Span<const char> data)
    {
        SC_TRY(SC::Result::Explicit(used + data.sizeInBytes() <= storage.sizeInBytes()));
        ::memcpy(storage.data() + used, data.data(), data.sizeInBytes());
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

        const bool addedData = readable->eventData.addListener<HttpsBodyCollector, &HttpsBodyCollector::onData>(*this);
        SC_TESTING_ASSERT_RELEASE(addedData);
        const bool addedEnd = readable->eventEnd.addListener<HttpsBodyCollector, &HttpsBodyCollector::onEnd>(*this);
        SC_TESTING_ASSERT_RELEASE(addedEnd);
    }

    void detach()
    {
        if (readable != nullptr)
        {
            (void)readable->eventData.removeListener<HttpsBodyCollector, &HttpsBodyCollector::onData>(*this);
            (void)readable->eventEnd.removeListener<HttpsBodyCollector, &HttpsBodyCollector::onEnd>(*this);
        }
        readable      = nullptr;
        response      = nullptr;
        onEndCallback = {};
    }

    void onData(SC::AsyncBufferView::ID bufferID)
    {
        SC::Span<const char> data;
        if (readable == nullptr or not readable->getBuffersPool().getReadableData(bufferID, data) or
            (not discardData and not append(data)))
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

#if SC_PLATFORM_WINDOWS || SC_PLATFORM_APPLE || SC_PLATFORM_LINUX
struct SystemTrustHttpsOutcome
{
    SC::Result clientError = SC::Result(true);

    int clientErrors = 0;
    int responses    = 0;

    bool responseCompleted = false;
    bool timedOut          = false;
    bool usedTls12         = false;
    bool usedHttp11Alpn    = false;
    bool usedNoAlpn        = false;
};

static SC::Result runSystemTrustHttpsScenario(SC::StringSpan url, SC::TlsBackendKind backend,
                                              SystemTrustHttpsOutcome& outcome)
{
    SC::AsyncEventLoop loop;
    SC_TRY(createHttpsTestEventLoop(loop));

    SC::HttpAsyncClientConnection<4, 6, 8 * 1024, 8 * 1024> clientStorage;
    SC::HttpAsyncClient                                     client;
    SC_TRY(client.init(clientStorage));

    SC::HttpsClientOptions clientOptions;
    clientOptions.backend.backend    = backend;
    clientOptions.tls.verifyMode     = SC::TlsVerifyMode::VerifyPeer;
    clientOptions.tls.maximumVersion = SC::TlsVersion::TLS12;

    SC::HttpsClientTransport transport;
    transport.setOptions(clientOptions);
    SC_TRY(transport.init(client));

    HttpsBodyCollector collector;
    collector.discardData = true;

    struct Context
    {
        SystemTrustHttpsOutcome*  outcome   = nullptr;
        SC::HttpsClientTransport* transport = nullptr;
        HttpsBodyCollector*       collector = nullptr;

        void onResponse(SC::HttpAsyncClientResponse& response)
        {
            outcome->responses++;
            outcome->usedTls12      = transport->getTlsInfo().negotiatedVersion == SC::TlsVersion::TLS12;
            outcome->usedHttp11Alpn = transport->getTlsInfo().applicationProtocol == "http/1.1";
            outcome->usedNoAlpn     = transport->getTlsInfo().applicationProtocol.isEmpty();

            SC::Function<void(SC::HttpAsyncClientResponse&)> onEnd;
            onEnd.bind<Context, &Context::onBodyEnd>(*this);
            collector->attach(response, SC::move(onEnd));
        }

        void onBodyEnd(SC::HttpAsyncClientResponse&) { outcome->responseCompleted = true; }

        void onError(SC::Result result)
        {
            outcome->clientError = result;
            outcome->clientErrors++;
        }
    } context;

    context.outcome   = &outcome;
    context.transport = &transport;
    context.collector = &collector;

    client.onResponse.bind<Context, &Context::onResponse>(context);
    client.onError.bind<Context, &Context::onError>(context);

    SC::AsyncLoopTimeout timeout;
    timeout.callback = [&](SC::AsyncLoopTimeout::Result&)
    {
        outcome.timedOut = true;
        (void)client.close();
    };
    SC_TRY(timeout.start(loop, SC::TimeMs{30000}));
    loop.excludeFromActiveCount(timeout);

    SC_TRY(client.get(loop, url));
    SC_TRY(loop.run());

    collector.detach();
    SC_TRY(client.close());
    SC_TRY(transport.close());
    SC_TRY(loop.close());
    SC_TRY(SC::Result::Explicit(not outcome.timedOut));
    return SC::Result(true);
}

struct VerifiedHttpsOutcome
{
    SC::Result clientError = SC::Result(true);

    SC::TlsVersion negotiatedVersion = SC::TlsVersion::Unknown;

    int clientErrors   = 0;
    int responses      = 0;
    int serverErrors   = 0;
    int serverRequests = 0;

    SC::size_t serverPlaintextBytes = 0;

    SC::size_t clientTlsWriteAttempts = 0;
    SC::size_t clientTlsWriteBytes    = 0;

    bool serverPlaintextObservationValid = true;
    bool serverMetadataValid             = true;
    bool serverMetadataVisible           = false;

    bool bodyMatches       = false;
    bool responseCompleted = false;
    bool usedTls12         = false;
    bool usedHttp11Alpn    = false;
    bool usedNoAlpn        = false;
};

static SC::Result runVerifiedHttpsScenario(SC::uint16_t port, SC::TlsBackendKind clientBackend,
                                           SC::TlsBackendKind serverBackend, SC::Span<const char> certificate,
                                           SC::Span<const char> privateKey, SC::Span<const char> trustedRoots,
                                           VerifiedHttpsOutcome& outcome, SC::Span<const char> pkcs12Identity = {},
                                           SC::StringSpan    pkcs12Password      = {},
                                           SC::TlsVerifyMode clientVerifyMode    = SC::TlsVerifyMode::VerifyPeer,
                                           SC::int64_t       timeoutMilliseconds = 3000,
                                           SC::TlsVersion    protocolVersion     = SC::TlsVersion::TLS12)
{
    SC::AsyncEventLoop loop;
    SC_TRY(createHttpsTestEventLoop(loop));

#if SC_PLATFORM_LINUX
    SC::StringSpan serverAddress = "127.0.0.1";
#else
    char resolvedAddressStorage[256] = {};

    SC::Span<char> resolvedAddress = resolvedAddressStorage;

    const SC::ResultSocket resolved = SC::SocketDNS::resolveDNS("localhost", resolvedAddress);
    if (not resolved)
    {
        const long resolverError = resolved.contextKind == SC::SocketErrorContextKind::ResolverError
                                       ? static_cast<long>(resolved.context.resolverError)
                                       : 0;
        ::printf("HTTPS fixture DNS failure: context=%u resolver=%ld networking_initialized=%d\n",
                 static_cast<unsigned>(resolved.contextKind), resolverError,
                 SC::SocketNetworking::isNetworkingInited() ? 1 : 0);
    }
    SC_TRY(resolved);
    SC::StringSpan serverAddress(resolvedAddress, true, SC::StringEncoding::Ascii);
#endif

    using ServerConnection = SC::HttpAsyncConnection<4, 6, 8 * 1024, 8 * 1024>;
    // The scenario runs serially. Reserve space off the Windows stack, but
    // construct fresh slots so no borrowed streams survive between scenarios.
    struct Slots
    {
        ServerConnection          http[2];
        SC::HttpsServerConnection tls[2];
    };
    alignas(Slots) static unsigned char storage[sizeof(Slots)];
    auto&                               slots = *reinterpret_cast<Slots*>(storage);
    SC::placementNew(slots);
    const auto releaseSlots      = SC::MakeDeferred([&] { SC::dtor(slots); });
    auto&      serverConnections = slots.http;
    using ForeignConnection      = SC::HttpAsyncConnection<1, 1, 256, 256>;
    ForeignConnection foreignConnections[3];

    SC::HttpAsyncServer foreignServer;
    SC_TRY(foreignServer.init(SC::Span<ForeignConnection>(foreignConnections)));

    SC::HttpAsyncServer      server;
    auto&                    serverTlsConnections = slots.tls;
    SC::HttpsServerTransport serverTransport;
    for (const auto& connection : serverConnections)
        SC_TRY(SC::Result::Explicit(serverTransport.getTlsInfo(connection) == nullptr));

    SC::HttpsServerOptions serverOptions;
    serverOptions.backend.backend                     = serverBackend;
    serverOptions.tls.minimumVersion                  = protocolVersion;
    serverOptions.tls.maximumVersion                  = protocolVersion;
    serverOptions.tls.certificate.pemCertificateChain = certificate;
    serverOptions.tls.certificate.pemPrivateKey       = privateKey;
    SC_TRY(setNativeTestIdentity(serverOptions, pkcs12Identity, pkcs12Password));

    SC_TRY(server.init(SC::Span<ServerConnection>(serverConnections)));
    serverTransport.setOptions(serverOptions);
    const SC::Result serverTransportResult = serverTransport.init(server, serverTlsConnections);
    if (not serverTransportResult)
    {
        (void)serverTransport.close();
        (void)loop.close();
        return serverTransportResult;
    }
    for (const auto& connection : serverConnections)
        SC_TRY(SC::Result::Explicit(serverTransport.getTlsInfo(connection) == nullptr));
    SC_TRY(server.start(loop, serverAddress, port));

    struct PlaintextObserver
    {
        SC::AsyncReadableStream* stream  = nullptr;
        VerifiedHttpsOutcome*    outcome = nullptr;

        ~PlaintextObserver()
        {
            if (stream != nullptr)
                (void)stream->eventData.removeListener<PlaintextObserver, &PlaintextObserver::onData>(*this);
        }

        void onData(SC::AsyncBufferView::ID bufferID)
        {
            SC::Span<const char> bytes;
            if (not stream->getBuffersPool().getReadableData(bufferID, bytes))
                outcome->serverPlaintextObservationValid = false;
            else
                outcome->serverPlaintextBytes += bytes.sizeInBytes();
        }
    } plaintextObservers[2];

    for (SC::size_t index = 0; index < 2; ++index)
    {
        PlaintextObserver& observer = plaintextObservers[index];
        observer.stream             = &serverTlsConnections[index].tlsTransport.readable();
        observer.outcome            = &outcome;
        SC_TRY(SC::Result::Explicit(
            observer.stream->eventData.addListener<PlaintextObserver, &PlaintextObserver::onData>(observer)));
    }

    SC::AsyncLoopTimeout serverErrorStopTimer;
    struct ServerErrorContext
    {
        VerifiedHttpsOutcome*     outcome   = nullptr;
        SC::HttpAsyncServer*      server    = nullptr;
        SC::HttpsServerTransport* transport = nullptr;

        SC::Span<ServerConnection> slots;

        SC::AsyncEventLoop*   loop  = nullptr;
        SC::AsyncLoopTimeout* timer = nullptr;

        void onError(SC::Result)
        {
            outcome->serverErrors++;
            for (SC::size_t index = 0; index < 2; ++index)
                outcome->serverMetadataValid =
                    outcome->serverMetadataValid and transport->getTlsInfo(slots[index]) == nullptr;
            timer->callback.bind<ServerErrorContext, &ServerErrorContext::onStop>(*this);
            (void)timer->start(*loop, SC::TimeMs{0});
        }

        void onStop(SC::AsyncLoopTimeout::Result&) { (void)server->stop(); }
    } serverErrorContext;

    serverErrorContext.outcome   = &outcome;
    serverErrorContext.server    = &server;
    serverErrorContext.transport = &serverTransport;
    serverErrorContext.slots     = serverConnections;
    serverErrorContext.loop      = &loop;
    serverErrorContext.timer     = &serverErrorStopTimer;

    struct RequestContext
    {
        VerifiedHttpsOutcome*     outcome   = nullptr;
        SC::HttpsServerTransport* transport = nullptr;

        SC::Span<ForeignConnection> foreign;

        SC::TlsBackendKind backend = SC::TlsBackendKind::None;
        SC::TlsVersion     version = SC::TlsVersion::Unknown;

        void onRequest(SC::HttpConnection& connection)
        {
            outcome->serverRequests++;
            const SC::HttpsServerTransport& readOnly = *transport;
            const auto*                     info     = readOnly.getTlsInfo(connection);
            outcome->serverMetadataVisible           = info != nullptr;
            const bool backendMatches =
                info != nullptr and (backend == SC::TlsBackendKind::Auto or info->backend == backend);
            const bool versionMatches = info != nullptr and info->negotiatedVersion == version;
            const bool cipherValid    = info != nullptr and (info->backend == SC::TlsBackendKind::Schannel or
                                                          info->backend == SC::TlsBackendKind::SecureTransport or
                                                          not info->cipherName.isEmpty());
            const bool alpnValid =
                info != nullptr and (info->applicationProtocol.isEmpty() or info->applicationProtocol == "http/1.1");
            const bool indexedForeignUnavailable =
                readOnly.getTlsInfo(foreign[connection.getConnectionID().getIndex()]) == nullptr;
            const bool extraForeignUnavailable = readOnly.getTlsInfo(foreign[2]) == nullptr;
            outcome->serverMetadataValid       = outcome->serverMetadataValid and info != nullptr and backendMatches and
                                           versionMatches and cipherValid and alpnValid and
                                           indexedForeignUnavailable and extraForeignUnavailable;
            (void)connection.response.sendBody(200, "VERIFIED");
        }
    } requestContext;
    requestContext.outcome   = &outcome;
    requestContext.transport = &serverTransport;
    requestContext.foreign   = foreignConnections;
    requestContext.backend   = serverBackend;
    requestContext.version   = protocolVersion;
    server.onRequest.bind<RequestContext, &RequestContext::onRequest>(requestContext);
    server.onError.bind<ServerErrorContext, &ServerErrorContext::onError>(serverErrorContext);

#if SC_PLATFORM_APPLE
    const bool observeClientWrites = clientBackend == SC::TlsBackendKind::SecureTransport;
    if (observeClientWrites)
    {
        SC_TRY(SC::Result::Explicit(serverBackend == SC::TlsBackendKind::OpenSSL3));
    }
#endif

    SC::HttpAsyncClientConnection<4, 6, 8 * 1024, 8 * 1024> clientStorage;
    SC::HttpAsyncClient                                     client;
    SC_TRY(client.init(clientStorage));

    SC::HttpsClientOptions clientOptions;
    clientOptions.backend.backend    = clientBackend;
    clientOptions.tls.verifyMode     = clientVerifyMode;
    clientOptions.tls.minimumVersion = protocolVersion;
    clientOptions.tls.maximumVersion = protocolVersion;
    clientOptions.tls.caCertificates = trustedRoots;

    SC::HttpsClientTransport clientTransport;
    clientTransport.setOptions(clientOptions);
    SC_TRY(clientTransport.init(client));

#if SC_PLATFORM_APPLE
    if (observeClientWrites)
        SC::TlsTestHooks::observeWrites(SC::HttpsTestHooks::connection(clientTransport), true);
#endif

    char               bodyStorage[64];
    HttpsBodyCollector collector;
    collector.storage = bodyStorage;

    struct Context
    {
        VerifiedHttpsOutcome*     outcome   = nullptr;
        SC::HttpsClientTransport* transport = nullptr;
        HttpsBodyCollector*       collector = nullptr;
        SC::HttpAsyncServer*      server    = nullptr;
        SC::AsyncLoopTimeout*     stopTimer = nullptr;
        SC::AsyncEventLoop*       loop      = nullptr;

        void onResponse(SC::HttpAsyncClientResponse& response)
        {
            outcome->responses++;
            outcome->negotiatedVersion = transport->getTlsInfo().negotiatedVersion;
            outcome->usedTls12         = transport->getTlsInfo().negotiatedVersion == SC::TlsVersion::TLS12;
            outcome->usedHttp11Alpn    = transport->getTlsInfo().applicationProtocol == "http/1.1";
            outcome->usedNoAlpn        = transport->getTlsInfo().applicationProtocol.isEmpty();

            SC::Function<void(SC::HttpAsyncClientResponse&)> onEnd;
            onEnd.bind<Context, &Context::onBodyEnd>(*this);
            collector->attach(response, SC::move(onEnd));
        }

        void onBodyEnd(SC::HttpAsyncClientResponse&)
        {
            outcome->responseCompleted = true;
            outcome->bodyMatches       = bytesEqual(collector->view(), {"VERIFIED", 8});
            scheduleStop();
        }

        void onError(SC::Result result)
        {
            outcome->clientError = result;
            outcome->clientErrors++;
            scheduleStop();
        }

        void scheduleStop()
        {
            stopTimer->callback.bind<Context, &Context::onStop>(*this);
            (void)stopTimer->start(*loop, SC::TimeMs{0});
        }

        void onStop(SC::AsyncLoopTimeout::Result&) { (void)server->stop(); }
    } context;

    SC::AsyncLoopTimeout stopTimer;
    context.outcome   = &outcome;
    context.transport = &clientTransport;
    context.collector = &collector;
    context.server    = &server;
    context.stopTimer = &stopTimer;
    context.loop      = &loop;

    client.onResponse.bind<Context, &Context::onResponse>(context);
    client.onError.bind<Context, &Context::onError>(context);

    bool                 timedOut = false;
    SC::AsyncLoopTimeout timeout;
    timeout.callback = [&](SC::AsyncLoopTimeout::Result&)
    {
        timedOut = true;
        (void)server.stop();
    };
    SC_TRY(timeout.start(loop, SC::TimeMs{timeoutMilliseconds}));
    loop.excludeFromActiveCount(timeout);

    SC::String url = SC::StringEncoding::Ascii;
    SC_TRY(SC::StringBuilder::format(url, "https://localhost:{}/", port));
    SC_TRY(client.get(loop, url.view()));
    SC_TRY(loop.run());

#if SC_PLATFORM_APPLE
    if (observeClientWrites)
        SC::TlsTestHooks::readWrites(SC::HttpsTestHooks::connection(clientTransport), outcome.clientTlsWriteAttempts,
                                     outcome.clientTlsWriteBytes);
#endif

    SC_TRY(client.close());
    SC_TRY(server.close());
    SC_TRY(loop.run());
    for (const auto& connection : serverConnections)
        SC_TRY(SC::Result::Explicit(serverTransport.getTlsInfo(connection) == nullptr));
    SC_TRY(clientTransport.close());
    SC_TRY(serverTransport.close());
    for (const auto& connection : serverConnections)
        SC_TRY(SC::Result::Explicit(serverTransport.getTlsInfo(connection) == nullptr));
    SC_TRY(loop.close());
    SC_TRY(SC::Result::Explicit(not timedOut));
    SC_TRY(SC::Result::Explicit(outcome.serverPlaintextObservationValid));
    SC_TRY(SC::Result::Explicit(outcome.serverMetadataValid));
    SC_TRY(SC::Result::Explicit(outcome.serverMetadataVisible == (outcome.serverRequests != 0)));
    return SC::Result(true);
}

#if SC_PLATFORM_WINDOWS || SC_PLATFORM_LINUX
static SC::Result readIndependentClientFixture(SC::StringSpan path, SC::Span<char> storage,
                                               SC::Span<const char>& contents)
{
    SC::FileDescriptor file;
    SC_TRY(file.open(path, SC::FileOpen::Read));
    SC::Span<char> actual;
    SC_TRY(file.readUntilFullOrEOF(storage, actual));
    SC_TRY(SC::Result::Explicit(not actual.empty() and actual.sizeInBytes() < storage.sizeInBytes()));
    contents = {actual.data(), actual.sizeInBytes()};
    return file.close();
}
#endif

static SC::Result writeIndependentClientCAFile(SC::StringSpan path, SC::Span<const char> certificate)
{
    SC::FileDescriptor file;
    SC_TRY(file.open(path, SC::FileOpen::Write));
    SC_TRY(file.write(certificate, 0));
    return file.close();
}

static SC::Result runIndependentClientHttpsServer(
    SC::uint16_t port, SC::TlsBackendKind backend, SC::StringSpan caPath, int expectedErrors, int expectedRequests = 1,
    bool continueAfterExpectedErrors = false, SC::Span<const char> pkcs12Identity = {},
    SC::Span<const char> trustedRoot = {}, SC::StringSpan completionPath = {}, bool waitForPeerCompletion = false,
    const SC::TlsSchannelBorrowedIdentity* borrowedIdentity = nullptr,
    SC::TlsVersion                         protocolVersion  = SC::TlsVersion::TLS12)
{
    SC_TRY(SC::Result::Explicit(not waitForPeerCompletion or not completionPath.isEmpty()));
    SC::AsyncEventLoop loop;
    SC_TRY(createHttpsTestEventLoop(loop));

    using ServerConnection = SC::HttpAsyncConnection<4, 6, 8 * 1024, 8 * 1024>;
    static ServerConnection serverConnections[1];

    static SC::HttpsServerConnection tlsConnections[1];

    SC::HttpAsyncServer      server;
    SC::HttpsServerTransport transport;

    SC::StringSpan httpProtocols[] = {"http/1.1"};

    SC::HttpsServerOptions options;
    options.backend.backend                     = backend;
    options.tls.minimumVersion                  = protocolVersion;
    options.tls.maximumVersion                  = protocolVersion;
    options.tls.certificate.pemCertificateChain = {HttpsTestCertificate, sizeof(HttpsTestCertificate) - 1};
    options.tls.certificate.pemPrivateKey       = {HttpsTestPrivateKey, sizeof(HttpsTestPrivateKey) - 1};
    options.tls.alpnProtocols                   = httpProtocols;
#if SC_PLATFORM_WINDOWS || SC_PLATFORM_APPLE
    char   identity[8192];
    size_t identitySize = 0;
    if (borrowedIdentity != nullptr)
    {
        options.tls.schannelBorrowedIdentity = *borrowedIdentity;
        options.tls.certificate              = {};
    }
    else if (pkcs12Identity.empty())
    {
        SC_TRY(setDefaultNativeTestIdentity(options, identity));
    }
    else
    {
        SC_TRY(decodeBase64(pkcs12Identity, identity, identitySize));
        SC_TRY(setNativeTestIdentity(options, {identity, identitySize}, "matrix"));
    }
    options.tls.alpnProtocols = {};
#endif

#if SC_PLATFORM_LINUX
    (void)pkcs12Identity;
    (void)borrowedIdentity;
#endif

    SC_TRY(server.init(SC::Span<ServerConnection>(serverConnections)));
    transport.setOptions(options);
    SC_TRY(transport.init(server, SC::Span<SC::HttpsServerConnection>(tlsConnections)));
    SC_TRY(server.start(loop, "127.0.0.1", port));

    SC::AsyncLoopTimeout readyTimer;
    SC::AsyncLoopTimeout stopTimer;
    struct Context
    {
        SC::HttpAsyncServer*  server    = nullptr;
        SC::AsyncEventLoop*   loop      = nullptr;
        SC::AsyncLoopTimeout* stopTimer = nullptr;
        SC::AsyncLoopTimeout* timeout   = nullptr;

        SC::Result responseResult = SC::Result(true);
        SC::Result observedError  = SC::Result(true);
        SC::Result readyResult    = SC::Result(true);

        SC::StringSpan caPath;
        SC::StringSpan completionPath;

        SC::Span<const char> trustedRoot;

        SC::HttpsServerTransport* transport       = nullptr;
        SC::TlsVersion            protocolVersion = SC::TlsVersion::TLS12;

        int expectedErrors   = 0;
        int expectedRequests = 1;
        int requests         = 0;
        int errors           = 0;

        bool continueAfterExpectedErrors = false;
        bool waitForPeerCompletion       = false;

        bool responseSent  = false;
        bool ready         = false;
        bool stopScheduled = false;
        bool timedOut      = false;
        bool terminal      = false;
        bool peerDrained   = false;

        void onReady(SC::AsyncLoopTimeout::Result&)
        {
            readyResult = writeIndependentClientCAFile(caPath, trustedRoot);
            ready       = readyResult;
            if (not readyResult)
            {
                (void)server->stop();
            }
            else if (waitForPeerCompletion)
            {
                stopScheduled = stopTimer->start(*loop, SC::TimeMs{50});
            }
        }

        void onRequest(SC::HttpConnection& httpConnection)
        {
            requests++;
            if (protocolVersion == SC::TlsVersion::TLS13)
            {
                const auto* info = transport->getTlsInfo(httpConnection);
                responseResult = SC::Result::Explicit(info != nullptr and info->negotiatedVersion == protocolVersion and
                                                      not info->cipherName.isEmpty());
                if (not responseResult)
                {
                    (void)server->stop();
                    return;
                }
            }
            responseResult = httpConnection.response.sendBody(200, "INDEPENDENT");
            responseSent   = responseResult;
            if (not stopScheduled and requests >= expectedRequests and errors >= expectedErrors)
            {
                stopScheduled = stopTimer->start(*loop, SC::TimeMs{50});
            }
        }

        void onError(SC::Result result)
        {
            if (errors == 0)
            {
                observedError = result;
            }
            errors++;
            if (continueAfterExpectedErrors and errors <= expectedErrors)
            {
                if (requests >= expectedRequests and errors >= expectedErrors)
                {
                    stopScheduled = stopTimer->start(*loop, SC::TimeMs{50});
                }
                return;
            }
            if (expectedErrors == 0 or errors >= expectedErrors)
            {
                terminal = true;
                (void)stopTimer->stop(*loop);
                (void)timeout->stop(*loop);
                (void)server->stop();
            }
        }

        void onStop(SC::AsyncLoopTimeout::Result&)
        {
            if (terminal)
                return;
            if (not completionPath.isEmpty())
            {
                SC::FileDescriptor completed;
                if (not completed.open(completionPath, SC::FileOpen::Read))
                {
                    stopScheduled = stopTimer->start(*loop, SC::TimeMs{50});
                    return;
                }
            }
            if (waitForPeerCompletion)
            {
                if (server->getConnections().getNumActiveConnections() != 0)
                {
                    stopScheduled = stopTimer->start(*loop, SC::TimeMs{50});
                    return;
                }
                peerDrained = true;
            }
            terminal = true;
            (void)timeout->stop(*loop);
            (void)server->stop();
        }

        void onTimeout(SC::AsyncLoopTimeout::Result&)
        {
            timedOut = true;
            terminal = true;
            (void)stopTimer->stop(*loop);
            (void)server->stop();
        }
    } context;

    context.server          = &server;
    context.loop            = &loop;
    context.stopTimer       = &stopTimer;
    context.caPath          = caPath;
    context.completionPath  = completionPath;
    context.transport       = &transport;
    context.protocolVersion = protocolVersion;

    context.trustedRoot = trustedRoot.empty()
                              ? SC::Span<const char>{HttpsTestCertificate, sizeof(HttpsTestCertificate) - 1}
                              : trustedRoot;

    context.expectedErrors   = expectedErrors;
    context.expectedRequests = expectedRequests;

    context.continueAfterExpectedErrors = continueAfterExpectedErrors;
    context.waitForPeerCompletion       = waitForPeerCompletion;

    readyTimer.callback.bind<Context, &Context::onReady>(context);
    stopTimer.callback.bind<Context, &Context::onStop>(context);
    server.onRequest.bind<Context, &Context::onRequest>(context);
    server.onError.bind<Context, &Context::onError>(context);

    SC::AsyncLoopTimeout timeout;
    context.timeout = &timeout;
    timeout.callback.bind<Context, &Context::onTimeout>(context);
    SC_TRY(timeout.start(loop, SC::TimeMs{10000}));
    SC_TRY(readyTimer.start(loop, SC::TimeMs{0}));
    SC_TRY(loop.run());

    SC_TRY(server.close());
    SC_TRY(transport.close());
    SC_TRY(loop.close());
    SC_TRY(context.readyResult);
    SC_TRY(SC::Result::Explicit(context.ready));
    SC_TRY(context.responseResult);
    if (not continueAfterExpectedErrors and expectedErrors == 0 and context.errors != 0)
    {
        return context.observedError;
    }
    if (context.timedOut)
    {
        return SC::Result(false);
    }
    if (expectedErrors == 0 or continueAfterExpectedErrors)
    {
        SC_TRY(SC::Result::Explicit(context.requests == expectedRequests and context.errors == expectedErrors and
                                    context.responseSent == (expectedRequests > 0) and context.stopScheduled and
                                    (not waitForPeerCompletion or context.peerDrained)));
    }
    else
    {
        SC_TRY(SC::Result::Explicit(context.requests == 0 and context.errors == expectedErrors));
    }
    return SC::Result(true);
}

#if SC_PLATFORM_LINUX
static SC::Result runIndependentServerHttpsClient(SC::uint16_t port, SC::TlsBackendKind backend)
{
    SC::ProcessEnvironment environment;
    SC::StringSpan         caPath;
    SC_TRY(SC::Result::Explicit(environment.get("SC_TLS13_PEER_CERTIFICATE", caPath)));
    char                 caStorage[8192];
    SC::Span<const char> ca;
    SC_TRY(readIndependentClientFixture(caPath, caStorage, ca));

    SC::AsyncEventLoop loop;
    SC_TRY(createHttpsTestEventLoop(loop));
    SC::HttpAsyncClientConnection<4, 6, 8 * 1024, 8 * 1024> storage;
    SC::HttpsClient                                         client;
    auto options               = SC::HttpsClient::forVersion(SC::TlsVersion::TLS13);
    options.backend            = backend;
    options.tls.caCertificates = ca;
    SC_TRY(client.init(loop, storage, options));

    char               body[32];
    HttpsBodyCollector collector;
    collector.storage = body;
    SC::AsyncLoopTimeout timeout;
    struct Context
    {
        SC::HttpsClient*      client    = nullptr;
        SC::AsyncEventLoop*   loop      = nullptr;
        SC::AsyncLoopTimeout* timeout   = nullptr;
        HttpsBodyCollector*   collector = nullptr;
        SC::TlsBackendKind    backend   = SC::TlsBackendKind::None;

        SC::Result error  = SC::Result(true);
        SC::Result closed = SC::Result(true);

        unsigned responses  = 0;
        int      statusCode = 0;
        bool     completed  = false;
        bool     timedOut   = false;

        void finish()
        {
            (void)timeout->stop(*loop);
            closed = client->stop();
        }

        void onResponse(SC::HttpAsyncClientResponse& response)
        {
            responses++;
            statusCode = response.getParser().statusCode;
            SC::Function<void(SC::HttpAsyncClientResponse&)> onEnd;
            onEnd.bind<Context, &Context::onBodyEnd>(*this);
            collector->attach(response, SC::move(onEnd));
        }

        void onBodyEnd(SC::HttpAsyncClientResponse& response)
        {
            const auto& info = client->getTlsInfo();
            completed        = response.getParser().statusCode == 200 and info.backend == backend and
                        info.negotiatedVersion == SC::TlsVersion::TLS13 and not info.cipherName.isEmpty() and
                        collector->valid and bytesEqual(collector->view(), {"INDEPENDENT", 11});
            finish();
        }

        void onError(SC::Result result)
        {
            error = result;
            finish();
        }
        void onTimeout(SC::AsyncLoopTimeout::Result&)
        {
            timedOut = true;
            finish();
        }
    } context;
    context.client    = &client;
    context.loop      = &loop;
    context.timeout   = &timeout;
    context.collector = &collector;
    context.backend   = backend;
    client.onResponse.bind<Context, &Context::onResponse>(context);
    client.onError.bind<Context, &Context::onError>(context);
    timeout.callback.bind<Context, &Context::onTimeout>(context);
    SC::String url = SC::StringEncoding::Ascii;
    SC_TRY(SC::StringBuilder::format(url, "https://localhost:{}/response.txt", port));
    SC_TRY(timeout.start(loop, SC::TimeMs{5000}));
    SC_TRY(client.get(url.view()));
    SC_TRY(loop.run());
    if (not context.completed or context.timedOut)
    {
        ::printf("TLS13 independent client backend=%u responses=%u status=%d completed=%d timeout=%d "
                 "body=%zu valid=%d ended=%d bytes='%.*s'\n",
                 static_cast<unsigned>(backend), context.responses, context.statusCode, context.completed ? 1 : 0,
                 context.timedOut ? 1 : 0, collector.used, collector.valid ? 1 : 0, collector.ended ? 1 : 0,
                 static_cast<int>(collector.used), body);
    }
    SC_TRY(client.close());
    SC_TRY(loop.close());
    SC_TRY(context.error);
    SC_TRY(context.closed);
    return SC::Result::Explicit(context.completed and context.responses == 1 and not context.timedOut);
}
#endif

#if SC_PLATFORM_WINDOWS || SC_PLATFORM_APPLE
static SC::Result runNativeIndependentClientHttpsServer(SC::uint16_t port, int expectedErrors, int expectedRequests = 1,
                                                        bool continueAfterExpectedErrors = false)
{
    SC::ProcessEnvironment environment;
    SC::StringSpan         caPath;
    SC_TRY(SC::Result::Explicit(environment.get("SC_HTTPS_INDEPENDENT_CA_PATH", caPath)));
#if SC_PLATFORM_WINDOWS
    static TlsTestBorrowedIdentity fixture;
    SC_TRY(SC::Result::Explicit(fixture.load()));
    SC::StringSpan completionPath;
    SC_TRY(SC::Result::Explicit(environment.get("SC_HTTPS_INDEPENDENT_DONE_PATH", completionPath)));
    return runIndependentClientHttpsServer(port, SC::TlsBackendKind::Schannel, caPath, expectedErrors, expectedRequests,
                                           continueAfterExpectedErrors, {}, fixture.rootCertificatePem, completionPath,
                                           true, &fixture.identity);
#else
    return runIndependentClientHttpsServer(port, SC::TlsBackendKind::Auto, caPath, expectedErrors, expectedRequests,
                                           continueAfterExpectedErrors);
#endif
}
#endif

static SC::Result runHttpsServerHandshakeTimeout(SC::uint16_t port)
{
    SC::AsyncEventLoop loop;
    SC_TRY(createHttpsTestEventLoop(loop));

    using ServerConnection = SC::HttpAsyncConnection<4, 6, 8 * 1024, 8 * 1024>;
    ServerConnection    serverConnections[1];
    SC::HttpAsyncServer server;

    SC::HttpsServerConnection serverTlsConnections[1];
    SC::HttpsServerTransport  serverTransport;

    SC::HttpsServerOptions serverOptions;
#if SC_PLATFORM_WINDOWS || SC_PLATFORM_APPLE
    char identity[4096];
    bool nativeAvailable = false;
    SC_TRY(expectNativeTlsServerAvailability(nativeAvailable));
    if (nativeAvailable)
    {
        serverOptions.backend.backend = SC::TlsBackendKind::Auto;
        SC_TRY(setDefaultNativeTestIdentity(serverOptions, identity));
    }
    else
#endif
    {
        serverOptions.backend.backend                     = SC::TlsBackendKind::OpenSSL3;
        serverOptions.tls.certificate.pemCertificateChain = {HttpsTestCertificate, sizeof(HttpsTestCertificate) - 1};
        serverOptions.tls.certificate.pemPrivateKey       = {HttpsTestPrivateKey, sizeof(HttpsTestPrivateKey) - 1};
    }
    serverOptions.handshakeTimeout = SC::TimeMs{20};

    SC_TRY(server.init(SC::Span<ServerConnection>(serverConnections)));
    serverTransport.setOptions(serverOptions);
    SC_TRY(serverTransport.init(server, serverTlsConnections));
    SC_TRY(server.start(loop, "127.0.0.1", port));

    struct ClientThreadParams
    {
        SC::uint16_t port   = 0;
        SC::Result   result = SC::Result(false);
    } clientParams;
    clientParams.port = port;

    SC::Thread clientThread;
    auto       clientThreadFunction = [&clientParams](SC::Thread& thread)
    {
        thread.setThreadName(SC_NATIVE_STR("HttpsServerHandshakeTimeoutPeer"));
        SC::SocketDescriptor socket;
        SC::SocketClient     client(socket);
        SC::Result           result = socket.create(SC::SocketFlags::AddressFamilyIPV4);
        if (result)
        {
            result = client.connect("127.0.0.1", clientParams.port);
        }
        if (result)
        {
            SC::Thread::Sleep(250);
            result = socket.close();
        }
        clientParams.result = result;
    };
    SC_TRY(clientThread.start(clientThreadFunction));

    SC::AsyncLoopTimeout stopTimer;
    struct Context
    {
        SC::HttpAsyncServer*  server    = nullptr;
        SC::AsyncEventLoop*   loop      = nullptr;
        SC::AsyncLoopTimeout* stopTimer = nullptr;

        SC::Result callbackResult = SC::Result(true);
        SC::Result observedError  = SC::Result(true);
        int        serverErrors   = 0;
        bool       timedOut       = false;
        bool       unexpectedHttp = false;

        SC::HttpsServerTransport* transport      = nullptr;
        SC::HttpConnection*       httpConnection = nullptr;

        bool metadataUnavailable = false;

        void onRequest(SC::HttpConnection&)
        {
            unexpectedHttp = true;
            callbackResult = server->stop();
        }

        void onError(SC::Result result)
        {
            serverErrors++;
            metadataUnavailable  = transport->getTlsInfo(*httpConnection) == nullptr;
            observedError        = result;
            SC::Result scheduled = stopTimer->start(*loop, SC::TimeMs{0});
            if (not scheduled)
            {
                callbackResult = scheduled;
                (void)server->stop();
            }
        }

        void onStop(SC::AsyncLoopTimeout::Result&) { callbackResult = server->stop(); }

        void onTimeout(SC::AsyncLoopTimeout::Result&)
        {
            timedOut = true;
            if (server->isStarted())
            {
                callbackResult = server->stop();
            }
        }
    } context;

    context.server         = &server;
    context.loop           = &loop;
    context.stopTimer      = &stopTimer;
    context.transport      = &serverTransport;
    context.httpConnection = &serverConnections[0];
    stopTimer.callback.bind<Context, &Context::onStop>(context);
    server.onRequest.bind<Context, &Context::onRequest>(context);
    server.onError.bind<Context, &Context::onError>(context);

    SC::AsyncLoopTimeout timeout;
    timeout.callback.bind<Context, &Context::onTimeout>(context);
    SC_TRY(timeout.start(loop, SC::TimeMs{2000}));
    loop.excludeFromActiveCount(timeout);

    SC_TRY(loop.run());
    SC_TRY(context.callbackResult);
    SC_TRY(SC::Result::Explicit(not context.timedOut));
    SC_TRY(SC::Result::Explicit(not context.unexpectedHttp));
    SC_TRY(SC::Result::Explicit(context.serverErrors == 1));
    SC_TRY(SC::Result::Explicit(context.metadataUnavailable));
    SC_TRY(SC::Result::Explicit(
        resultEquals(context.observedError,
                     SC::Result::Error(SC::HttpsResultCategory, SC::HttpsError::ServerTransportTLSHandshakeTimedOut))));

    SC_TRY(clientThread.join());
    SC_TRY(clientParams.result);
    SC_TRY(server.close());
    SC_TRY(serverTransport.close());
    return loop.close();
}

#if SC_PLATFORM_WINDOWS || SC_PLATFORM_APPLE
static SC::Result runNativeServerShutdownDuringHandshake(SC::uint16_t port, SC::uint16_t reusePort)
{
    SC::AsyncEventLoop loop;
    SC_TRY(createHttpsTestEventLoop(loop));

    using ServerConnection = SC::HttpAsyncConnection<4, 6, 8 * 1024, 8 * 1024>;
    ServerConnection    serverConnections[1];
    SC::HttpAsyncServer server;

    SC::HttpsServerConnection serverTlsConnections[1];
    SC::HttpsServerTransport  serverTransport;

    char identity[4096];

    SC::HttpsServerOptions serverOptions;
    serverOptions.backend.backend = SC::TlsBackendKind::Auto;
    SC_TRY(setDefaultNativeTestIdentity(serverOptions, identity));
    serverOptions.handshakeTimeout = SC::TimeMs{5000};

    SC_TRY(server.init(SC::Span<ServerConnection>(serverConnections)));
    serverTransport.setOptions(serverOptions);
    SC_TRY(serverTransport.init(server, serverTlsConnections));
    SC_TRY(server.start(loop, "127.0.0.1", port));

    struct ClientThreadParams
    {
        SC::uint16_t port   = 0;
        SC::Result   result = SC::Result(false);
    } clientParams;
    clientParams.port = port;

    SC::Thread clientThread;
    auto       clientThreadFunction = [&clientParams](SC::Thread& thread)
    {
        thread.setThreadName(SC_NATIVE_STR("HttpsNativeShutdownPeer"));
        SC::SocketDescriptor socket;
        SC::SocketClient     client(socket);
        SC::Result           result = socket.create(SC::SocketFlags::AddressFamilyIPV4);
        if (result)
        {
            result = client.connect("127.0.0.1", clientParams.port);
        }
        if (result)
        {
            SC::Thread::Sleep(250);
            result = socket.close();
        }
        clientParams.result = result;
    };
    SC_TRY(clientThread.start(clientThreadFunction));

    SC::AsyncLoopTimeout shutdownTimer;
    struct ShutdownContext
    {
        SC::HttpAsyncServer*       server         = nullptr;
        SC::HttpsServerConnection* connection     = nullptr;
        SC::HttpsServerTransport*  transport      = nullptr;
        SC::HttpConnection*        httpConnection = nullptr;
        SC::AsyncEventLoop*        loop           = nullptr;
        SC::AsyncLoopTimeout*      shutdownTimer  = nullptr;

        SC::Result callbackResult = SC::Result(true);

        bool sawActiveHandshake  = false;
        bool metadataUnavailable = false;
        bool stoppedServer       = false;
        bool timedOut            = false;

        void poll(SC::AsyncLoopTimeout::Result&)
        {
            if (connection->tlsBackend.isInitialized() and
                connection->tlsTransport.getConnection().getState() == SC::TlsConnectionState::Handshaking)
            {
                sawActiveHandshake  = true;
                metadataUnavailable = transport->getTlsInfo(*httpConnection) == nullptr;
                callbackResult      = server->stop();
                stoppedServer       = callbackResult;
                return;
            }
            callbackResult = shutdownTimer->start(*loop, SC::TimeMs{1});
            if (not callbackResult and server->isStarted())
            {
                (void)server->stop();
            }
        }

        void onTimeout(SC::AsyncLoopTimeout::Result&)
        {
            timedOut = true;
            if (server->isStarted())
            {
                callbackResult = server->stop();
            }
        }
    } shutdownContext;

    shutdownContext.server         = &server;
    shutdownContext.connection     = &serverTlsConnections[0];
    shutdownContext.transport      = &serverTransport;
    shutdownContext.httpConnection = &serverConnections[0];
    shutdownContext.loop           = &loop;
    shutdownContext.shutdownTimer  = &shutdownTimer;
    shutdownTimer.callback.bind<ShutdownContext, &ShutdownContext::poll>(shutdownContext);
    SC_TRY(shutdownTimer.start(loop, SC::TimeMs{1}));

    SC::AsyncLoopTimeout timeout;
    timeout.callback.bind<ShutdownContext, &ShutdownContext::onTimeout>(shutdownContext);
    SC_TRY(timeout.start(loop, SC::TimeMs{2000}));
    loop.excludeFromActiveCount(timeout);

    SC_TRY(loop.run());
    SC_TRY(shutdownContext.callbackResult);
    SC_TRY(SC::Result::Explicit(not shutdownContext.timedOut));
    SC_TRY(SC::Result::Explicit(shutdownContext.sawActiveHandshake));
    SC_TRY(SC::Result::Explicit(shutdownContext.metadataUnavailable));
    SC_TRY(SC::Result::Explicit(shutdownContext.stoppedServer));
    SC_TRY(clientThread.join());
    SC_TRY(clientParams.result);
    SC_TRY(server.close());
    SC_TRY(serverTransport.close());
    SC_TRY(SC::Result::Explicit(not serverTlsConnections[0].tlsBackend.isInitialized()));
    SC_TRY(SC::Result::Explicit(serverTlsConnections[0].tlsTransport.getConnection().getState() ==
                                SC::TlsConnectionState::Closed));
    SC_TRY(loop.close());

    SC::AsyncEventLoop reuseLoop;
    SC_TRY(createHttpsTestEventLoop(reuseLoop));
    SC_TRY(server.init(SC::Span<ServerConnection>(serverConnections)));
    SC_TRY(serverTransport.init(server, serverTlsConnections));
    SC_TRY(server.start(reuseLoop, "127.0.0.1", reusePort));
    SC_TRY(server.stop());
    SC_TRY(server.close());
    SC_TRY(serverTransport.close());
    return reuseLoop.close();
}
#endif

#if SC_PLATFORM_WINDOWS
#endif

#if SC_PLATFORM_LINUX
static SC::Result expectLinuxHttpsTrustMatrix(SC::uint16_t basePort, SC::TlsBackendKind clientBackend,
                                              SC::TlsBackendKind serverBackend,
                                              SC::TlsVersion     protocolVersion = SC::TlsVersion::TLS12)
{
    using SC::Result;
    using SC::Span;

    constexpr Span<const char> certificate{HttpsTestCertificate, sizeof(HttpsTestCertificate) - 1};
    constexpr Span<const char> key{HttpsTestPrivateKey, sizeof(HttpsTestPrivateKey) - 1};
    constexpr Span<const char> root{HttpsTestRootCertificate, sizeof(HttpsTestRootCertificate) - 1};
    constexpr Span<const char> wrongHost{HttpsTestWrongHostCertificate, sizeof(HttpsTestWrongHostCertificate) - 1};
    constexpr Span<const char> wrongHostKey{HttpsTestWrongHostPrivateKey, sizeof(HttpsTestWrongHostPrivateKey) - 1};

    const auto run = [&](SC::uint16_t offset, Span<const char> leaf, Span<const char> privateKey,
                         Span<const char> roots, VerifiedHttpsOutcome& outcome)
    {
        return runVerifiedHttpsScenario(basePort + offset, clientBackend, serverBackend, leaf, privateKey, roots,
                                        outcome, {}, {}, SC::TlsVerifyMode::VerifyPeer, 3000, protocolVersion);
    };

    VerifiedHttpsOutcome trusted;
    SC_TRY(run(0, certificate, key, certificate, trusted));
    SC_TRY(Result::Explicit(trusted.clientErrors == 0 and trusted.responses == 1 and trusted.serverRequests == 1 and
                            trusted.responseCompleted and trusted.bodyMatches and
                            trusted.negotiatedVersion == protocolVersion and trusted.usedHttp11Alpn));

    struct Identity
    {
        Span<const char> certificate;
        Span<const char> key;
        Span<const char> roots;
    };
    const Identity rejectedPeers[] = {
        {certificate, key, {}},
        {wrongHost, wrongHostKey, wrongHost},
        {{HttpsTestExpiredCertificate, sizeof(HttpsTestExpiredCertificate) - 1},
         {HttpsTestExpiredPrivateKey, sizeof(HttpsTestExpiredPrivateKey) - 1},
         root},
        {{HttpsTestMissingIntermediateCertificate, sizeof(HttpsTestMissingIntermediateCertificate) - 1},
         {HttpsTestMissingIntermediatePrivateKey, sizeof(HttpsTestMissingIntermediatePrivateKey) - 1},
         root},
    };
    SC::uint16_t offset = 1;
    for (const Identity& peer : rejectedPeers)
    {
        VerifiedHttpsOutcome rejected;
        SC_TRY(run(offset++, peer.certificate, peer.key, peer.roots, rejected));
        SC_TRY(Result::Explicit(rejected.clientErrors == 1 and rejected.responses == 0 and
                                rejected.serverRequests == 0 and not rejected.responseCompleted));
    }

    static constexpr char malformedCertificate[] = "not a PEM certificate";
    const Identity        invalidIdentities[]    = {
        {{malformedCertificate, sizeof(malformedCertificate) - 1}, key, certificate},
        {certificate, wrongHostKey, certificate},
    };
    for (const Identity& identity : invalidIdentities)
    {
        VerifiedHttpsOutcome rejected;
        SC_TRY(Result::Explicit(not run(offset++, identity.certificate, identity.key, identity.roots, rejected)));
        SC_TRY(Result::Explicit(rejected.serverErrors == 0 and rejected.responses == 0 and
                                rejected.serverRequests == 0 and not rejected.responseCompleted));
    }
    return SC::Result(true);
}
#endif
#endif

#if SC_PLATFORM_WINDOWS || SC_PLATFORM_APPLE || SC_PLATFORM_LINUX
template <SC::TlsVersion FixedVersion>
static SC::Result checkPortableHttpsServerVersion(SC::uint16_t port, SC::TlsVersion required = FixedVersion,
                                                  bool usePem = false)
{
    using namespace SC;
    using Connection = HttpAsyncConnection<4, 6, 8 * 1024, 8 * 1024>;
    using Server     = HttpsServer<2, FixedVersion>;
    printf("Fixed bytes: HTTP slot=%zu TLS connection=%zu HTTPS socket slot=%zu server(1)=%zu server(2)=%zu "
           "server(4)=%zu\n",
           sizeof(Connection), sizeof(TlsConnection), sizeof(HttpsServerConnection),
           sizeof(HttpsServer<1, FixedVersion>), sizeof(Server), sizeof(HttpsServer<4, FixedVersion>));
#if SC_PLATFORM_APPLE && defined(__BLOCKS__)
    static_assert(sizeof(HttpsServer<4, TlsVersion::TLS13>) < sizeof(HttpsServer<4>) / 2, "Unused socket slots");
    printf("Network slot=%zu\n", sizeof(TlsNetworkConnection) + sizeof(TlsNetworkConnectionStorage) +
                                     sizeof(TlsNetworkConnection*) + sizeof(HttpsNetworkServerConnection));
#endif
    static Connection slots[2];
    static Server     server;
    AsyncEventLoop    loop;
    SC_TRY(createHttpsTestEventLoop(loop));
    struct Context
    {
        Server&          server;
        AsyncEventLoop&  loop;
        AsyncLoopTimeout timeout;
        Result           result = Result(true);
        int              ready  = 0;

        void stop(Result status)
        {
            if (result)
                result = status;
            (void)timeout.unschedule(loop);
            if (server.isStarted())
            {
                Result stopped = server.stop();
                if (result)
                    result = stopped;
            }
        }

        void onReady()
        {
            ++ready;
#if SC_PLATFORM_WINDOWS
            static TlsTestBorrowedIdentity fixture;
            size_t                         length = 0;
            if (getenv_s(&length, nullptr, 0, "SC_TLS_BORROWED_WRONG_DER") != 0)
                return stop(Result(false));
            const bool chain = length > 1;
            if (not(chain ? fixture.load() : fixture.loadLeaf()))
                return stop(Result(false));
            TlsServerIdentity candidate;
            candidate.keyName       = StringSpan::fromNullTerminated(fixture.missingKeyName, StringEncoding::Utf16);
            candidate.intermediates = fixture.identity.intermediateCertificatesDer;
            candidate.certificate   = fixture.identity.leafCertificateDer;
            if (server.replaceIdentity(candidate))
                return stop(Result(false));
            candidate.keyName = fixture.identity.keyName;
            if (chain)
            {
                candidate.certificate = fixture.wrongLeafDer;
                if (server.replaceIdentity(candidate))
                    return stop(Result(false));
            }
            candidate.certificate = fixture.identity.leafCertificateDer;
            if (not server.replaceIdentity(candidate) or server.hasPreviousIdentityPeers())
                return stop(Result(false));
#elif SC_PLATFORM_APPLE && defined(__BLOCKS__)
            if (network and not server.replaceIdentity(TlsServerIdentity{})
                                    .isError(HttpsResultCategory, HttpsError::ServerRotationUnsupported))
                return stop(Result(false));
#endif
            stop(Result::Explicit(server.isReady() and not server.close()));
        }

        bool network = false;
        Context(Server& instance, AsyncEventLoop& eventLoop) : server(instance), loop(eventLoop) {}
    } context(server, loop);
    server.onRequest = [](HttpConnection&) {};
    server.onError.template bind<Context, &Context::stop>(context);
    server.onReady.template bind<Context, &Context::onReady>(context);
    context.timeout.callback = [&context](AsyncLoopTimeout::Result&) { context.stop(Result(false)); };

    const TlsVersion versions[] = {TlsVersion::TLS13, TlsVersion::TLS12, TlsVersion::TLS13};
    for (auto version : versions)
    {
        HttpsServerOptions options = Server::forVersion(version);
        SC_TRY(Result::Explicit(options.tls.minimumVersion == version and options.tls.maximumVersion == version));
        SC_TRY(Result::Explicit(not server.start(loop, slots, "127.0.0.1", port, options)));
        SC_TRY(Result::Explicit(not server.isStarted()));
        SC_TRY(server.close());
#if SC_PLATFORM_WINDOWS || SC_PLATFORM_APPLE
        char identity[4096];
        SC_TRY(setDefaultNativeTestIdentity(options, identity));
#else
        options.tls.certificate.pemCertificateChain = {HttpsTestCertificate, sizeof(HttpsTestCertificate) - 1};
        options.tls.certificate.pemPrivateKey       = {HttpsTestPrivateKey, sizeof(HttpsTestPrivateKey) - 1};
#endif
#if SC_PLATFORM_APPLE && defined(__BLOCKS__)
        if (usePem and (required == TlsVersion::Unknown or required == version))
        {
            TlsServerIdentity source;
            source.certificate = {HttpsTestAppleCertificate, sizeof(HttpsTestAppleCertificate) - 1};
            const auto reject  = [&](StringSpan key, TlsError expected) -> Result
            {
                source.privateKey = key.toCharSpan();
                SC_TRY(options.tls.setIdentity(source));
                const Result failed = server.start(loop, slots, "127.0.0.1", port, options);
                SC_TRY(Result::Explicit(failed.isError(TlsResultCategory, expected) and not server.isStarted()));
                return server.close();
            };
            SC_TRY(reject("-----BEGIN ENCRYPTED PRIVATE KEY-----\nAAAA\n-----END ENCRYPTED PRIVATE KEY-----",
                          TlsError::ApplePemKeyInvalid));
            SC_TRY(
                reject("-----BEGIN PRIVATE KEY-----\nAAAA\n-----END PRIVATE KEY-----", TlsError::ApplePemKeyInvalid));
            SC_TRY(reject(HttpsTestWrongHostPrivateKey, TlsError::ApplePemIdentityInvalid));
            source.privateKey = {HttpsTestPrivateKey, sizeof(HttpsTestPrivateKey) - 1};
            SC_TRY(options.tls.setIdentity(source));
        }
#else
        (void)usePem;
#endif
        if (required != TlsVersion::Unknown and version != required)
        {
            SC_TRY(Result::Explicit(server.start(loop, slots, "127.0.0.1", port, options)
                                        .isError(HttpsResultCategory, HttpsError::ServerInvalidConfiguration)));
            SC_TRY(server.close());
            continue;
        }
        SC_TRY(context.timeout.start(loop, TimeMs{5000}));
        context.network = options.backend.backend == TlsBackendKind::NetworkFramework;
        SC_TRY(server.start(loop, slots, "127.0.0.1", port, options));
        SC_TRY(Result::Explicit(not server.start(loop, slots, "127.0.0.1", port, options)));
        SC_TRY(loop.run());
        SC_TRY(context.result);
        SC_TRY(Result::Explicit(not server.isStarted() and not server.isReady()));
        SC_TRY(server.close());
        SC_TRY(server.close());
    }
    SC_TRY(loop.close());
    return Result::Explicit(context.ready == (required == TlsVersion::Unknown ? 3 : 2));
}

static SC::Result serveHttpsRotation(SC::uint16_t port, SC::TlsBackendKind backend)
{
    using namespace SC;
    using Connection = HttpAsyncConnection<4, 6, 8 * 1024, 8 * 1024>;
    static Connection slots[4];
#if SC_PLATFORM_APPLE
    static HttpsServer<4, TlsVersion::TLS12> server;
#else
    static HttpsNegotiatingServer<4> server;
#endif
    AsyncEventLoop loop;
    SC_TRY(createHttpsTestEventLoop(loop));
    auto options = server.forNegotiation(backend);
#if SC_PLATFORM_WINDOWS
    static TlsTestBorrowedIdentity fixture;
    static char                    renewed[16384];
    SC_TRY(Result::Explicit(fixture.load()));
    TlsServerIdentity first;
    first.certificate   = fixture.identity.leafCertificateDer;
    first.intermediates = fixture.identity.intermediateCertificatesDer;
    first.keyName       = fixture.identity.keyName;
    SC_TRY(options.tls.setIdentity(first));
    auto second = first;
    SC_TRY(Result::Explicit(fixture.certificate("SC_TLS_RENEWED_LEAF_DER", renewed, second.certificate)));
    auto invalid        = first;
    invalid.certificate = fixture.wrongLeafDer;
#else
    TlsServerCredentials first, second, invalid;
#if SC_PLATFORM_APPLE
    options = server.forVersion(TlsVersion::TLS12);
#endif
    const Span<const char> leaf{HttpsTestAppleCertificate, sizeof(HttpsTestAppleCertificate) - 1};
    const Span<const char> key{HttpsTestPrivateKey, sizeof(HttpsTestPrivateKey) - 1};
    const Span<const char> otherKey{HttpsTestWrongHostPrivateKey, sizeof(HttpsTestWrongHostPrivateKey) - 1};
    SC_TRY(options.setPemIdentity(first, leaf, key));
    SC_TRY(second.provision({HttpsTestWrongHostCertificate, sizeof(HttpsTestWrongHostCertificate) - 1}, otherKey));
    SC_TRY(invalid.provision(leaf, otherKey));
#endif
    SC_TRY(Result::Explicit(not server.replaceIdentity(second)));
    options.handshakeTimeout = TimeMs{2000};
    int        expired       = 0;
    const auto wrongPolicy   = server.forVersion(TlsVersion::TLS13);
    server.onRequest         = [](HttpConnection&) {};
    server.onError           = [](Result) {};
    SC_TRY(Result::Explicit(server.start(loop, slots, "127.0.0.1", port, wrongPolicy)
                                .isError(HttpsResultCategory, HttpsError::ServerInvalidConfiguration)));
    Result status   = Result(true);
    int    requests = 0;
    auto   handle   = [&](HttpConnection& peer) -> Result
    {
        switch (++requests)
        {
        case 1: SC_TRY(Result::Explicit(not server.replaceIdentity(invalid))); break;
        case 2:
            SC_TRY(server.replaceIdentity(second));
            SC_TRY(Result::Explicit(server.hasPreviousIdentityPeers()));
            SC_TRY(Result::Explicit(
                server.replaceIdentity(first).isError(HttpsResultCategory, HttpsError::ServerPreviousIdentityBusy)));
            break;
        case 3:
        case 4:
        case 5: SC_TRY(Result::Explicit(server.hasPreviousIdentityPeers())); break;
        case 6:
            SC_TRY(Result::Explicit(not server.hasPreviousIdentityPeers()));
            SC_TRY(server.replaceIdentity(first));
            break;
        }
        return peer.response.sendText(200, "ok");
    };
    server.onRequest = [&](HttpConnection& peer)
    {
        if (status)
            status = handle(peer);
    };
    auto handleError = [&](Result error)
    {
        if (error.isError(HttpsResultCategory, HttpsError::ServerTransportTLSHandshakeTimedOut) and requests == 5)
        {
            ++expired;
            return;
        }
        if (status)
            status = error;
    };
    server.onError = [&handleError](Result error) { handleError(error); };
    AsyncLoopTimeout timeout;
    timeout.callback = [&](AsyncLoopTimeout::Result&)
    {
        Result stopped = server.stop();
        if (status)
            status = stopped;
    };
    SC_TRY(server.start(loop, slots, "127.0.0.1", port, options));
    SC_TRY(timeout.start(loop, TimeMs{5000}));
    printf("Rotation ready\n");
    fflush(stdout);
    SC_TRY(loop.run());
    SC_TRY(server.close());
    SC_TRY(loop.close());
    SC_TRY(status);
    SC_TRY(Result::Explicit(requests == 7 and expired == 1 and not server.hasPreviousIdentityPeers()));
#if SC_PLATFORM_WINDOWS
    return Result(true);
#else
    options = {};
    SC_TRY(invalid.close());
    SC_TRY(second.close());
    return first.close();
#endif
}

#if SC_PLATFORM_APPLE || SC_PLATFORM_LINUX
static SC::Result checkPreparedHttpsRestart(SC::uint16_t port)
{
    using namespace SC;
    using Connection = HttpAsyncConnection<4, 6, 8 * 1024, 8 * 1024>;
    using Server     = HttpsServer<1>;
    static Connection slots[1];
    static Server     server;
    AsyncEventLoop    loop;
    SC_TRY(createHttpsTestEventLoop(loop));
    TlsServerCredentials first;
    TlsServerCredentials second;
    char                 firstKey[sizeof(HttpsTestPrivateKey)];
    memcpy(firstKey, HttpsTestPrivateKey, sizeof(firstKey));
    auto options = Server::forVersion(TlsVersion::TLS12);
    SC_TRY(options.setPemIdentity(first, {HttpsTestAppleCertificate, sizeof(HttpsTestAppleCertificate) - 1},
                                  {firstKey, sizeof(firstKey) - 1}));
    TlsProvisionReport  report;
    TlsProvisionOptions conflict;
    conflict.backend = TlsBackendKind::Schannel;
    conflict.report  = &report;
    SC_TRY(Result::Explicit(not options.setPemIdentity(second, {}, {}, conflict)));
    SC_TRY(Result::Explicit(report.primary.isError(TlsResultCategory, TlsError::ServerProvisionOptionsInvalid)));
    SC_TRY(Result::Explicit(
        options.setPemIdentity(second, {}, {}).isError(TlsResultCategory, TlsError::ServerIdentityInvalid)));
    SC_TRY(Result::Explicit(options.tls.certificate.pemPrivateKey.data() == firstKey));
    server.onRequest = [](HttpConnection&) {};
    server.onError   = [](Result) {};
    {
        HttpsPeerThreadParams occupied;
        SC_TRY(occupied.listen(port));
        const Result failed = server.start(loop, slots, "127.0.0.1", port, options);
        SC_TRY(Result::Explicit(failed.isError(SocketResultCategory, SocketError::AddressInUse)));
        SC_TRY(Result::Explicit(not server.isStarted()));
        SC_TRY(server.close());
        SC_TRY(occupied.listener.close());
    }

    // Prove the same first identity passes preflight once the port is free.
    SC_TRY(server.start(loop, slots, "127.0.0.1", port, options));
    SC_TRY(server.stop());
    SC_TRY(loop.run());
    SC_TRY(server.close());

    {
        HttpAsyncServer              http;
        static HttpsServerConnection tlsSlots[1];
        HttpsServerTransport         transport;
        SC_TRY(http.init(Span<Connection>(slots)));
        transport.setOptions(options);
        SC_TRY(transport.init(http, tlsSlots));
        SC_TRY(options.setPemIdentity(second,
                                      {HttpsTestWrongHostCertificate, sizeof(HttpsTestWrongHostCertificate) - 1},
                                      {HttpsTestWrongHostPrivateKey, sizeof(HttpsTestWrongHostPrivateKey) - 1}));
        transport.setOptions(options);
        SC_TRY(transport.close());
        SC_TRY(first.close());
        memset(firstKey, 0, sizeof(firstKey));
        SC_TRY(transport.init(http, tlsSlots));
        SC_TRY(transport.close());
        transport.setOptions({});
    }

    SC_TRY(server.start(loop, slots, "127.0.0.1", port, options));
    SC_TRY(server.stop());
    SC_TRY(loop.run());
    SC_TRY(server.close());
    options = {};
    SC_TRY(second.close());
    return loop.close();
}
#endif

static SC::Result checkPortableHttpsServer(SC::uint16_t port)
{
#if SC_PLATFORM_APPLE && defined(__BLOCKS__)
    SC_TRY(checkPortableHttpsServerVersion<SC::TlsVersion::Unknown>(port, SC::TlsVersion::Unknown, true));
#endif
    SC_TRY(checkPortableHttpsServerVersion<SC::TlsVersion::Unknown>(port));
    return checkPortableHttpsServerVersion<SC::TlsVersion::TLS13>(port);
}
#endif
} // namespace

#if defined(SC_TEST_TLS_NETWORK_FRAMEWORK)
#include "../../../Extra/Experimental/TlsNetworkFramework/Tests/HttpsNetworkFrameworkTestIntegration.inl"
#endif

struct SC::HttpsTest : public SC::TestCase
{
    HttpsTest(SC::TestReport& report) : TestCase(report, "HttpsTest")
    {
#if SC_PLATFORM_WINDOWS || SC_PLATFORM_APPLE || SC_PLATFORM_LINUX
        if (test_section("portable HTTPS server lifecycle", Execute::OnlyExplicit))
        {
            SC_TEST_EXPECT(checkPortableHttpsServer(report.mapPort(9073)));
        }
#if SC_PLATFORM_APPLE || SC_PLATFORM_LINUX
        if (test_section("prepared HTTPS identity restart", Execute::OnlyExplicit))
        {
            SC_TEST_EXPECT(checkPreparedHttpsRestart(report.mapPort(9074)));
        }
#endif
        if (test_section("live HTTPS identity rotation", Execute::OnlyExplicit))
        {
            SC_TEST_EXPECT(serveHttpsRotation(report.mapPort(9075), TlsBackendKind::Auto));
        }
#if SC_PLATFORM_LINUX
        if (test_section("live HTTPS OpenSSL identity rotation", Execute::OnlyExplicit))
        {
            SC_TEST_EXPECT(serveHttpsRotation(report.mapPort(9075), TlsBackendKind::OpenSSL3));
        }
#endif
#endif
#if defined(SC_TEST_TLS_NETWORK_FRAMEWORK)
#include "../../../Extra/Experimental/TlsNetworkFramework/Tests/HttpsNetworkFrameworkTestSections.inl"
#endif
#if SC_PLATFORM_LINUX
        if (test_section("external TLS EOF peer", Execute::OnlyExplicit))
        {
            const auto serve = [&]() -> Result
            {
                ProcessEnvironment environment;
                StringSpan         readyPath;
                SC_TRY(Result::Explicit(environment.get("SC_HTTPS_EOF_READY_PATH", readyPath)));
                StringSpan mode;
                SC_TRY(Result::Explicit(environment.get("SC_HTTPS_EOF_MODE", mode)));
                SC_TRY(Result::Explicit(mode == "abrupt" or mode == "graceful" or mode == "notified-truncated"));
                const bool notified  = mode != "abrupt";
                const bool truncated = mode != "graceful";

                SocketIPAddress address;
                SC_TRY(address.fromAddressPort("0.0.0.0", report.mapPort(9060)));
                SocketDescriptor listener;
                SC_TRY(listener.create(address.getAddressFamily()));
                SC_TRY(listener.setBlocking(false));
                SocketServer server(listener);
                SC_TRY(server.bind(address));
                SC_TRY(server.listen(1));
                FileDescriptor marker;
                SC_TRY(marker.open(readyPath, FileOpen::Write));
                SC_TRY(marker.writeString("EOF peer listening\n"));
                SC_TRY(marker.close());
                SocketDescriptor accepted;
                const int64_t    deadline = Time::Monotonic::now().getMonotonicMilliseconds() + 20000;
                while (not accepted.isValid() and Time::Monotonic::now().getMonotonicMilliseconds() < deadline)
                {
                    const auto result = server.accept(accepted);
                    if (not result)
                    {
                        SC_TRY(Result::Explicit(
                            result.result.isError(SocketResultCategory, SocketError::AcceptFailed) and
                            (result.context.nativeError == EAGAIN or result.context.nativeError == EWOULDBLOCK)));
                        Thread::Sleep(1);
                    }
                }
                SC_TRY(Result::Explicit(accepted.isValid()));
                SC_TRY(accepted.setBlocking(false));
                const int64_t writeDeadline = Time::Monotonic::now().getMonotonicMilliseconds() + 10000;
                SC_TRY(runOpenSSLHttpPeer(server, address.getAddressFamily(), 1, 0, 0, true, notified, 0, truncated,
                                          &accepted, writeDeadline));
                return server.close();
            };
            SC_TEST_EXPECT(serve());
        }
#endif
#if SC_PLATFORM_WINDOWS || SC_PLATFORM_APPLE
        testExternalNativeEof();
#endif
        if (test_section("portable HTTPS client lifecycle"))
        {
            AsyncEventLoop loop;
            SC_TEST_EXPECT(createHttpsTestEventLoop(loop));
            HttpAsyncClientConnection<4, 6, 8192, 8192> storage;
            HttpsClient                                 client;
            SC_TEST_EXPECT(not client.get("https://localhost/"));
            const TlsVersion versions[] = {TlsVersion::TLS12, TlsVersion::TLS13};
            for (auto version : versions)
            {
                const auto options = HttpsClient::forVersion(version);
                SC_TEST_EXPECT(options.tls.verifyMode == TlsVerifyMode::VerifyPeer);
                SC_TEST_EXPECT(client.init(loop, storage, options));
                SC_TEST_EXPECT(not client.init(loop, storage, options));
                SC_TEST_EXPECT(not client.get("http://localhost/"));
                HttpsClient::RequestOptions request;
                request.url = "http://localhost/";
                SC_TEST_EXPECT(not client.sendRequest(request));
                SC_TEST_EXPECT(client.stop());
                SC_TEST_EXPECT(not client.get("https://localhost/"));
                SC_TEST_EXPECT(loop.run());
                SC_TEST_EXPECT(client.close());
            }
            SC_TEST_EXPECT(loop.close());
        }
        if (test_section("client transport attachment is exclusive"))
        {
            HttpAsyncClient      client;
            HttpsClientTransport first;
            HttpsClientTransport competing;
            SC_TEST_EXPECT(first.init(client));
            SC_TEST_EXPECT(not competing.init(client));
            SC_TEST_EXPECT(competing.close());
            SC_TEST_EXPECT(not competing.init(client));
            SC_TEST_EXPECT(first.close());
            SC_TEST_EXPECT(competing.init(client));
            SC_TEST_EXPECT(first.close());
            SC_TEST_EXPECT(not first.init(client));
            SC_TEST_EXPECT(competing.close());
            SC_TEST_EXPECT(first.init(client));
            SC_TEST_EXPECT(first.close());
            {
                HttpsClientTransport previous;
                SC_TEST_EXPECT(previous.init(client));
                SC_TEST_EXPECT(previous.close());
                SC_TEST_EXPECT(competing.init(client));
            }
            {
                HttpsClientTransport rejected;
                SC_TEST_EXPECT(rejected.init(client).isError(HttpResultCategory, HttpError::TransportAlreadyClaimed));
            }
            SC_TEST_EXPECT(first.init(client).isError(HttpResultCategory, HttpError::TransportAlreadyClaimed));
            SC_TEST_EXPECT(competing.close());
            SC_TEST_EXPECT(client.setTransportSetup({[](HttpAsyncClientTransportSetup&) { return Result(true); }}));
            SC_TEST_EXPECT(first.init(client).isError(HttpResultCategory, HttpError::TransportHooksAlreadyConfigured));
            SC_TEST_EXPECT(first.close());
            SC_TEST_EXPECT(
                competing.init(client).isError(HttpResultCategory, HttpError::TransportHooksAlreadyConfigured));
            SC_TEST_EXPECT(client.clearTransportSetup());
            SC_TEST_EXPECT(first.init(client));
            SC_TEST_EXPECT(first.close());
        }
        if (test_section("structured errors and optional formatting"))
        {
            const Result failure = Result::Error(HttpsResultCategory, HttpsError::ClientTransportInvalidDNSHostname);
            SC_TEST_EXPECT(failure.isError(HttpsResultCategory, HttpsError::ClientTransportInvalidDNSHostname));
            char       output[64];
            const auto formatted = formatHttpsError(failure, output);
            SC_TEST_EXPECT(formatted);
            SC_TEST_EXPECT(StringSpan::fromNullTerminated(output, StringEncoding::Utf8) == "Invalid DNS hostname");
            const auto sizing = formatHttpsError(failure, {});
            SC_TEST_EXPECT(sizing.status == ResultErrorFormatStatus::InsufficientCapacity);
            SC_TEST_EXPECT(sizing.requiredCapacity == formatted.requiredCapacity);
            char truncated[1] = {'x'};
            SC_TEST_EXPECT(formatHttpsError(failure, truncated).status ==
                           ResultErrorFormatStatus::InsufficientCapacity);
            SC_TEST_EXPECT(truncated[0] == '\0');
            SC_TEST_EXPECT(formatHttpsError(Result(true), output).status == ResultErrorFormatStatus::NotAnError);
            SC_TEST_EXPECT(
                formatHttpsError(Result::Error(TlsResultCategory, TlsError::ConnectionMissingBackend), output).status ==
                ResultErrorFormatStatus::ForeignCategory);
            // The first reserved Network.framework code belongs to the isolated experiment.
            SC_TEST_EXPECT(formatHttpsError(Result::Error(HttpsResultCategory, 27u), output).status ==
                           ResultErrorFormatStatus::UnknownError);
            SC_TEST_EXPECT(formatHttpsError(Result::Error(HttpsResultCategory, 0xFFFFFFFFu), output).status ==
                           ResultErrorFormatStatus::UnknownError);
        }
        if (test_section("URL authority and ALPN policy"))
        {
            HttpsClientOptions options;

            options.tls.serverName = "other.example.com";
            SC_TEST_EXPECT(expectPreflightError(
                options, "https://example.com/",
                SC::Result::Error(SC::HttpsResultCategory,
                                  SC::HttpsError::ClientTransportTLSServerNameConflictsWithURLAuthority)));

            options.tls.serverName = {};
            SC_TEST_EXPECT(expectPreflightError(
                options, "https://127.0.0.1/",
                SC::Result::Error(SC::HttpsResultCategory,
                                  SC::HttpsError::ClientTransportVerifiedIPv4LiteralsAreNotSupported)));
            SC_TEST_EXPECT(
                expectPreflightError(options, "https://[::1]/",
                                     SC::Result::Error(SC::HttpsResultCategory,
                                                       SC::HttpsError::ClientTransportIPv6LiteralsAreNotSupported)));
            SC_TEST_EXPECT(expectPreflightError(
                options, "https://*.example.com/",
                SC::Result::Error(SC::HttpsResultCategory,
                                  SC::HttpsError::ClientTransportWildcardHostnamesAreNotSupported)));
            SC_TEST_EXPECT(expectPreflightError(
                options, "https://example.com./",
                SC::Result::Error(SC::HttpsResultCategory,
                                  SC::HttpsError::ClientTransportTrailingDotHostnamesAreNotSupported)));

            static constexpr char unicodeUrl[] = "https://\xC3\xA9xample.com/";
            SC_TEST_EXPECT(expectPreflightError(
                options, {{unicodeUrl, sizeof(unicodeUrl) - 1}, true, StringEncoding::Utf8},
                SC::Result::Error(SC::HttpsResultCategory,
                                  SC::HttpsError::ClientTransportUnicodeIDNAHostnamesAreNotSupported)));

            StringSpan unsupportedProtocols[] = {"h2"};
            options.tls.alpnProtocols         = unsupportedProtocols;
            SC_TEST_EXPECT(expectPreflightError(
                options, "https://example.com/",
                SC::Result::Error(SC::HttpsResultCategory, SC::HttpsError::ClientTransportSupportsHttp11ALPN)));

            StringSpan multipleProtocols[] = {"http/1.1", "h2"};
            options.tls.alpnProtocols      = multipleProtocols;
            SC_TEST_EXPECT(expectPreflightError(
                options, "https://example.com/",
                SC::Result::Error(SC::HttpsResultCategory, SC::HttpsError::ClientTransportSupportsHttp11ALPN)));
        }

        if (test_section("URL authority mutation corpus", Execute::OnlyExplicit))
        {
            SC_TEST_EXPECT(runHttpsAuthorityMutationCorpus());
        }

        testServerStorageAndBackendPolicy();

#if SC_PLATFORM_WINDOWS
        if (test_section("Windows HTTPS preflights TLS13 availability and identity"))
        {
            using Connection = HttpAsyncConnection<1, 1, 256, 256>;
            Connection                   httpConnections[1];
            static HttpsServerConnection tlsConnections[1];
            HttpAsyncServer              server;
            HttpsServerTransport         transport;
            SC_TEST_EXPECT(server.init(Span<Connection>(httpConnections)));
            for (const auto backend : {TlsBackendKind::Auto, TlsBackendKind::Schannel})
            {
                HttpsServerOptions options;
                options.backend.backend    = backend;
                options.tls.minimumVersion = TlsVersion::TLS13;
                transport.setOptions(options);
                TlsBackend probe;
                const bool available = probe.init() and probe.getCapabilities().supportsTLS13;
                SC_TEST_EXPECT(probe.close());
                const auto result = transport.init(server, tlsConnections);
                if (available)
                {
                    SC_TEST_EXPECT(
                        result.isError(TlsResultCategory, TlsError::ConnectionSchannelBorrowedIdentityInvalid));
                }
                else
                {
                    SC_TEST_EXPECT(
                        result.isError(TlsResultCategory, TlsError::BackendLoadedBackendCannotSatisfyOptions) or
                        result.isError(TlsResultCategory, TlsError::BackendNoUsableTLSBackendAvailable) or
                        result.isError(TlsResultCategory, TlsError::BackendRequestedBackendCannotSatisfyOptions));
                }
                SC_TEST_EXPECT(not tlsConnections[0].tlsBackend.isInitialized());
                SC_TEST_EXPECT(not server.isStarted());
                SC_TEST_EXPECT(server.claimTransport(&server));
                SC_TEST_EXPECT(server.releaseTransport(&server));
            }
            SC_TEST_EXPECT(transport.close());
            AsyncEventLoop loop;
            SC_TEST_EXPECT(createHttpsTestEventLoop(loop));
            SC_TEST_EXPECT(server.startExternal(loop));
            SC_TEST_EXPECT(server.stop());
            SC_TEST_EXPECT(server.close());
            SC_TEST_EXPECT(loop.close());
        }
#endif

        if (test_section("server TLS metadata requires an accepted connection"))
        {
            HttpsServerTransport        transport;
            const HttpsServerTransport& readOnly = transport;

            HttpConnection foreign;
            SC_TEST_EXPECT(readOnly.getTlsInfo(foreign) == nullptr);
            using Connection = HttpAsyncConnection<1, 1, 256, 256>;
            Connection      storage[2];
            HttpAsyncServer server;
            SC_TEST_EXPECT(server.init(Span<Connection>(storage)));
            for (const auto& connection : storage)
                SC_TEST_EXPECT(readOnly.getTlsInfo(connection) == nullptr);
        }

#if SC_PLATFORM_WINDOWS || SC_PLATFORM_APPLE
        if (test_section("native HTTPS server serves an Auto client"))
        {
            bool available = false;
            SC_TEST_EXPECT(expectNativeTlsServerAvailability(available));
            if (available)
            {
                char   identity[4096];
                size_t identitySize = 0;
                SC_TEST_EXPECT(decodeBase64({TestPkcs12Base64, sizeof(TestPkcs12Base64) - 1}, identity, identitySize));

                VerifiedHttpsOutcome outcome;
                SC_TEST_EXPECT(runVerifiedHttpsScenario(
                    report.mapPort(9068), TlsBackendKind::Auto, TlsBackendKind::Auto, {}, {}, {}, outcome,
                    {identity, identitySize}, "test", TlsVerifyMode::InsecureNoVerify, 15000));
                SC_TEST_EXPECT(outcome.clientErrors == 0);
                SC_TEST_EXPECT(outcome.serverErrors == 0);
                SC_TEST_EXPECT(outcome.responses == 1);
                SC_TEST_EXPECT(outcome.serverRequests == 1);
                SC_TEST_EXPECT(outcome.responseCompleted);
                SC_TEST_EXPECT(outcome.bodyMatches);
                SC_TEST_EXPECT(outcome.usedTls12);
                SC_TEST_EXPECT(outcome.usedNoAlpn);
            }
        }

        if (test_section("native HTTPS server accepts independent curl client", Execute::OnlyExplicit))
        {
            SC_TEST_EXPECT(runNativeIndependentClientHttpsServer(report.mapPort(9069), 0));
        }

        if (test_section("native HTTPS server reuses one slot for independent clients", Execute::OnlyExplicit))
        {
            SC_TEST_EXPECT(runNativeIndependentClientHttpsServer(report.mapPort(9075), 1, 7, true));
        }

        if (test_section("native HTTPS server rejects independent protocol violations", Execute::OnlyExplicit))
        {
            SC_TEST_EXPECT(runNativeIndependentClientHttpsServer(report.mapPort(9070), 2));
        }
#endif

#if SC_PLATFORM_WINDOWS
        if (test_section("Schannel TLS13 serves an Auto HTTPS client", Execute::OnlyExplicit))
        {
            // The ephemeral CI leaf is self-signed. Reject it before HTTP, then reopen the same endpoint.
            VerifiedHttpsOutcome rejected;
            SC_TEST_EXPECT(runVerifiedHttpsScenario(report.mapPort(9098), TlsBackendKind::Auto,
                                                    TlsBackendKind::Schannel, {}, {}, {}, rejected, {}, {},
                                                    TlsVerifyMode::Default, 15000, TlsVersion::TLS13));
            SC_TEST_EXPECT(
                rejected.clientErrors == 1 and
                rejected.clientError.isError(TlsResultCategory, TlsError::ConnectionSchannelPeerCertificateNotTrusted));
            SC_TEST_EXPECT(rejected.serverPlaintextBytes == 0 and rejected.serverRequests == 0);
            SC_TEST_EXPECT(rejected.responses == 0 and not rejected.responseCompleted);

            VerifiedHttpsOutcome outcome;
            SC_TEST_EXPECT(runVerifiedHttpsScenario(report.mapPort(9098), TlsBackendKind::Auto,
                                                    TlsBackendKind::Schannel, {}, {}, {}, outcome, {}, {},
                                                    TlsVerifyMode::InsecureNoVerify, 15000, TlsVersion::TLS13));
            SC_TEST_EXPECT(outcome.clientErrors == 0 and outcome.serverErrors == 0);
            SC_TEST_EXPECT(outcome.responses == 1 and outcome.serverRequests == 1);
            SC_TEST_EXPECT(outcome.responseCompleted and outcome.bodyMatches);
            SC_TEST_EXPECT(outcome.negotiatedVersion == TlsVersion::TLS13 and outcome.usedNoAlpn);
        }

        if (test_section("borrowed Schannel HTTPS serves independent peers", Execute::OnlyExplicit))
        {
            static TlsTestBorrowedIdentity fixture;
            SC_TEST_EXPECT(fixture.load());
            ProcessEnvironment environment;
            StringSpan         rootPath;
            StringSpan         caPath;
            StringSpan         completionPath;
            SC_TEST_EXPECT(environment.get("SC_TLS_BORROWED_ROOT_PEM", rootPath));
            SC_TEST_EXPECT(environment.get("SC_HTTPS_INDEPENDENT_CA_PATH", caPath));
            SC_TEST_EXPECT(environment.get("SC_HTTPS_INDEPENDENT_DONE_PATH", completionPath));
            char             rootStorage[4096];
            Span<const char> root;
            SC_TEST_EXPECT(readIndependentClientFixture(rootPath, rootStorage, root));
            const Result served =
                runIndependentClientHttpsServer(report.mapPort(9083), TlsBackendKind::Schannel, caPath, 0, 2, false, {},
                                                root, completionPath, true, &fixture.identity);
            SC_TEST_EXPECT(served);
        }

        if (test_section("Schannel server presents intermediate to root-only independent clients",
                         Execute::OnlyExplicit))
        {
            static TlsTestBorrowedIdentity fixture;
            SC_TEST_EXPECT(fixture.load());
            TlsTestSchannelKeys userBefore;
            TlsTestSchannelKeys machineBefore;
            TlsTestSchannelKeys userAfter;
            TlsTestSchannelKeys machineAfter;
            SC_TEST_EXPECT(userBefore.capture(false));
            SC_TEST_EXPECT(machineBefore.capture(true));
            ProcessEnvironment environment;
            StringSpan         caPath;
            SC_TEST_EXPECT(environment.get("SC_HTTPS_INDEPENDENT_CA_PATH", caPath));
            StringSpan completionPath;
            SC_TEST_EXPECT(environment.get("SC_HTTPS_INDEPENDENT_DONE_PATH", completionPath));
            const Result serverResult =
                runIndependentClientHttpsServer(report.mapPort(9080), TlsBackendKind::Schannel, caPath, 0, 2, false, {},
                                                fixture.rootCertificatePem, completionPath, true, &fixture.identity);
            SC_TEST_EXPECT(userAfter.capture(false));
            SC_TEST_EXPECT(machineAfter.capture(true));
            SC_TEST_EXPECT(userAfter.equals(userBefore));
            SC_TEST_EXPECT(machineAfter.equals(machineBefore));
            SC_TEST_EXPECT(serverResult);
        }

        if (test_section("Schannel server uses independent revocation fixture", Execute::OnlyExplicit))
        {
            static TlsTestBorrowedIdentity fixture;
            SC_TEST_EXPECT(fixture.load());
            ProcessEnvironment environment;

            StringSpan rootPath;
            StringSpan caPath;
            StringSpan completionPath;
            StringSpan mode;
            SC_TEST_EXPECT(environment.get("SC_HTTPS_REVOCATION_ROOT_PATH", rootPath));
            SC_TEST_EXPECT(environment.get("SC_HTTPS_INDEPENDENT_CA_PATH", caPath));
            SC_TEST_EXPECT(environment.get("SC_HTTPS_INDEPENDENT_DONE_PATH", completionPath));
            SC_TEST_EXPECT(environment.get("SC_HTTPS_REVOCATION_MODE", mode));
            const bool valid = StringView(mode) == "valid";
            SC_TEST_EXPECT(valid or StringView(mode) == "revoked" or StringView(mode) == "unavailable");

            char rootStorage[4096];

            Span<const char> root;
            SC_TEST_EXPECT(readIndependentClientFixture(rootPath, rootStorage, root));

            // Keep large audit snapshots off the constructor's stack. capture() refreshes observed entries.
            static TlsTestSchannelKeys userBefore;
            static TlsTestSchannelKeys machineBefore;
            static TlsTestSchannelKeys userAfter;
            static TlsTestSchannelKeys machineAfter;
            SC_TEST_EXPECT(userBefore.capture(false));
            SC_TEST_EXPECT(machineBefore.capture(true));
            const Result serverResult = runIndependentClientHttpsServer(report.mapPort(9082), TlsBackendKind::Schannel,
                                                                        caPath, 0, valid ? 1 : 0, false, {}, root,
                                                                        completionPath, true, &fixture.identity);
            SC_TEST_EXPECT(userAfter.capture(false));
            SC_TEST_EXPECT(machineAfter.capture(true));
            SC_TEST_EXPECT(userAfter.equals(userBefore));
            SC_TEST_EXPECT(machineAfter.equals(machineBefore));
            SC_TEST_EXPECT(serverResult);
        }
#endif

#if SC_PLATFORM_LINUX
        if (test_section("Linux TLS13 providers verify certificate policy", Execute::OnlyExplicit))
        {
            SC_TEST_EXPECT(expectLinuxHttpsTrustMatrix(report.mapPort(9180), TlsBackendKind::GnuTLS,
                                                       TlsBackendKind::OpenSSL3, TlsVersion::TLS13));
            SC_TEST_EXPECT(expectLinuxHttpsTrustMatrix(report.mapPort(9190), TlsBackendKind::OpenSSL3,
                                                       TlsBackendKind::GnuTLS, TlsVersion::TLS13));
        }

        if (test_section("write independent TLS13 peer fixtures", Execute::OnlyExplicit))
        {
            ProcessEnvironment environment;
            StringSpan         certificatePath;
            StringSpan         keyPath;
            SC_TEST_EXPECT(environment.get("SC_TLS13_PEER_CERTIFICATE", certificatePath));
            SC_TEST_EXPECT(environment.get("SC_TLS13_PEER_KEY", keyPath));
            SC_TEST_EXPECT(writeIndependentClientCAFile(certificatePath,
                                                        {HttpsTestCertificate, sizeof(HttpsTestCertificate) - 1}));
            SC_TEST_EXPECT(
                writeIndependentClientCAFile(keyPath, {HttpsTestPrivateKey, sizeof(HttpsTestPrivateKey) - 1}));
        }
        if (test_section("Linux TLS13 clients verify independent OpenSSL server", Execute::OnlyExplicit))
        {
            SC_TEST_EXPECT(runIndependentServerHttpsClient(report.mapPort(9093), TlsBackendKind::GnuTLS));
            SC_TEST_EXPECT(runIndependentServerHttpsClient(report.mapPort(9093), TlsBackendKind::OpenSSL3));
        }
        if (test_section("GnuTLS TLS13 server accepts independent curl client", Execute::OnlyExplicit))
        {
            checkIndependentServer(9068, TlsBackendKind::GnuTLS, 1, TlsVersion::TLS13);
        }
        if (test_section("OpenSSL3 TLS13 server accepts independent curl client", Execute::OnlyExplicit))
        {
            checkIndependentServer(9069, TlsBackendKind::OpenSSL3, 1, TlsVersion::TLS13);
        }

        if (test_section("GnuTLS server accepts independent curl client", Execute::OnlyExplicit))
        {
            checkIndependentServer(9062, TlsBackendKind::GnuTLS, 0);
        }

        if (test_section("OpenSSL3 server accepts independent curl client", Execute::OnlyExplicit))
        {
            checkIndependentServer(9063, TlsBackendKind::OpenSSL3, 0);
        }

        if (test_section("GnuTLS server rejects independent policy violations", Execute::OnlyExplicit))
        {
            checkIndependentServer(9065, TlsBackendKind::GnuTLS, 2);
        }

        if (test_section("OpenSSL3 server rejects independent policy violations", Execute::OnlyExplicit))
        {
            checkIndependentServer(9066, TlsBackendKind::OpenSSL3, 2);
        }
#endif

#if SC_PLATFORM_APPLE
        if (test_section("Secure Transport system trust interoperability", Execute::OnlyExplicit))
        {
            constexpr auto backend = TlsBackendKind::SecureTransport;
            checkSystemTrustSuccess("https://example.com/", backend);
            SC_TEST_EXPECT(
                checkSystemTrustRejection("https://self-signed.badssl.com/", backend)
                    .isError(TlsResultCategory, TlsError::ConnectionSecureTransportPeerCertificateNotTrusted));
            SC_TEST_EXPECT(not checkSystemTrustRejection("https://wrong.host.badssl.com/", backend));
            SC_TEST_EXPECT(not checkSystemTrustRejection("https://expired.badssl.com/", backend));
            checkSystemTrustSuccess("https://incomplete-chain.badssl.com/", backend);
        }

        if (test_section("Secure Transport verifies custom trust and hostname"))
        {
            if (probeOptionalBackend(TlsBackendKind::OpenSSL3))
            {
                VerifiedHttpsOutcome trusted;
                SC_TEST_EXPECT(runVerifiedHttpsScenario(
                    report.mapPort(9060), TlsBackendKind::SecureTransport, TlsBackendKind::OpenSSL3,
                    {HttpsTestAppleCertificate, sizeof(HttpsTestAppleCertificate) - 1},
                    {HttpsTestPrivateKey, sizeof(HttpsTestPrivateKey) - 1},
                    {HttpsTestAppleCertificate, sizeof(HttpsTestAppleCertificate) - 1}, trusted));
                SC_TEST_EXPECT(trusted.clientErrors == 0);
                SC_TEST_EXPECT(trusted.responses == 1);
                SC_TEST_EXPECT(trusted.serverRequests == 1);
                SC_TEST_EXPECT(trusted.serverPlaintextBytes > 0);
                SC_TEST_EXPECT(trusted.clientTlsWriteAttempts > 0);
                SC_TEST_EXPECT(trusted.clientTlsWriteBytes > 0);
                SC_TEST_EXPECT(trusted.responseCompleted);
                SC_TEST_EXPECT(trusted.bodyMatches);
                SC_TEST_EXPECT(trusted.usedTls12);
                SC_TEST_EXPECT(trusted.usedNoAlpn);

                constexpr Span<const char> localhostKey{HttpsTestPrivateKey, sizeof(HttpsTestPrivateKey) - 1};
                constexpr Span<const char> root{HttpsTestRootCertificate, sizeof(HttpsTestRootCertificate) - 1};
                constexpr Span<const char> wrongHost{HttpsTestAppleWrongHostCertificate,
                                                     sizeof(HttpsTestAppleWrongHostCertificate) - 1};
                constexpr Span<const char> future{HttpsTestAppleFutureCertificate,
                                                  sizeof(HttpsTestAppleFutureCertificate) - 1};

                SC_TEST_EXPECT(
                    checkSecureTransportTrustRejection(9061, {HttpsTestCertificate, sizeof(HttpsTestCertificate) - 1},
                                                       localhostKey, {})
                        .isError(TlsResultCategory, TlsError::ConnectionSecureTransportPeerCertificateNotTrusted));
                SC_TEST_EXPECT(
                    checkSecureTransportTrustRejection(9062, wrongHost, localhostKey, wrongHost)
                        .isError(TlsResultCategory, TlsError::ConnectionSecureTransportPeerCertificateNameMismatch));
                SC_TEST_EXPECT(
                    checkSecureTransportTrustRejection(
                        9063, {HttpsTestExpiredCertificate, sizeof(HttpsTestExpiredCertificate) - 1},
                        {HttpsTestExpiredPrivateKey, sizeof(HttpsTestExpiredPrivateKey) - 1}, root)
                        .isError(TlsResultCategory, TlsError::ConnectionSecureTransportPeerCertificateExpired));

                const Result futureError = checkSecureTransportTrustRejection(9068, future, localhostKey, future);
                // macOS 13 SecTrust reports errSecCertificateExpired for this future leaf as well.
                SC_TEST_EXPECT(
                    futureError.isError(TlsResultCategory,
                                        TlsError::ConnectionSecureTransportPeerCertificateNotYetValid) or
                    futureError.isError(TlsResultCategory, TlsError::ConnectionSecureTransportPeerCertificateExpired));
                SC_TEST_EXPECT(not checkSecureTransportTrustRejection(
                    9064,
                    {HttpsTestMissingIntermediateCertificate, sizeof(HttpsTestMissingIntermediateCertificate) - 1},
                    {HttpsTestMissingIntermediatePrivateKey, sizeof(HttpsTestMissingIntermediatePrivateKey) - 1},
                    root));

                static constexpr char malformedCertificate[] = "not a PEM certificate";
                VerifiedHttpsOutcome  malformedChain;
                SC_TEST_EXPECT(not runVerifiedHttpsScenario(
                    report.mapPort(9065), TlsBackendKind::SecureTransport, TlsBackendKind::OpenSSL3,
                    {malformedCertificate, sizeof(malformedCertificate) - 1},
                    {HttpsTestPrivateKey, sizeof(HttpsTestPrivateKey) - 1},
                    {HttpsTestCertificate, sizeof(HttpsTestCertificate) - 1}, malformedChain));
                SC_TEST_EXPECT(malformedChain.clientErrors == 0);
                SC_TEST_EXPECT(malformedChain.responses == 0);
                SC_TEST_EXPECT(malformedChain.serverRequests == 0);
                SC_TEST_EXPECT(not malformedChain.responseCompleted);
            }
        }

#endif

#if SC_PLATFORM_WINDOWS
        testSchannelMalformedTls();

        if (test_section("Schannel system trust interoperability", Execute::OnlyExplicit))
        {
            constexpr auto backend = TlsBackendKind::Schannel;
            // Use the same IPv4 endpoint as the rejection controls on IPv4-only Windows guests.
            checkSystemTrustSuccess("https://badssl.com/", backend);
            const auto expectRejection = [this](StringSpan url, TlsError expected)
            {
                const Result actual = checkSystemTrustRejection(url, TlsBackendKind::Schannel);
                if (not actual.isError(TlsResultCategory, expected))
                    recordExpectation(url, actual);
                SC_TEST_EXPECT(actual.isError(TlsResultCategory, expected));
            };
            expectRejection("https://self-signed.badssl.com/", TlsError::ConnectionSchannelPeerCertificateNotTrusted);
            expectRejection("https://untrusted-root.badssl.com/",
                            TlsError::ConnectionSchannelPeerCertificateNotTrusted);
            expectRejection("https://wrong.host.badssl.com/", TlsError::ConnectionSchannelPeerCertificateNameMismatch);
            expectRejection("https://expired.badssl.com/", TlsError::ConnectionSchannelPeerCertificateExpired);
            checkSystemTrustSuccess("https://incomplete-chain.badssl.com/", backend);
        }
#endif

#if SC_PLATFORM_LINUX
        if (test_section("Linux providers system trust interoperability", Execute::OnlyExplicit))
        {
            static constexpr TlsBackendKind backends[] = {TlsBackendKind::GnuTLS, TlsBackendKind::OpenSSL3};
            for (TlsBackendKind backendKind : backends)
            {
                if (probeOptionalBackend(backendKind))
                {
                    checkSystemTrustSuccess("https://example.com/", backendKind, true);
                    (void)checkSystemTrustRejection("https://self-signed.badssl.com/", backendKind);
                    SC_TEST_EXPECT(not checkSystemTrustRejection("https://wrong.host.badssl.com/", backendKind));
                    SC_TEST_EXPECT(not checkSystemTrustRejection("https://expired.badssl.com/", backendKind));
                    SC_TEST_EXPECT(not checkSystemTrustRejection("https://incomplete-chain.badssl.com/", backendKind));
                }
            }
        }

        if (test_section("Linux providers verify trust and HTTP/1.1 ALPN"))
        {
            TlsBackendOptions gnuTLSOptions;
            gnuTLSOptions.backend = TlsBackendKind::GnuTLS;
            TlsBackendOptions openSSLOptions;
            openSSLOptions.backend = TlsBackendKind::OpenSSL3;

            TlsBackend gnuTLSProbe;
            TlsBackend openSSLProbe;
            Result     gnuTLSResult  = gnuTLSProbe.init(gnuTLSOptions);
            Result     openSSLResult = openSSLProbe.init(openSSLOptions);
            if (gnuTLSResult and openSSLResult)
            {
                SC_TEST_EXPECT(gnuTLSProbe.close());
                SC_TEST_EXPECT(openSSLProbe.close());

                TlsBackendOptions autoOptions;
                autoOptions.requireClient  = true;
                autoOptions.minimumVersion = TlsVersion::TLS12;
                TlsBackend automaticBackend;
                SC_TEST_EXPECT(automaticBackend.init(autoOptions));
                SC_TEST_EXPECT(automaticBackend.getKind() == TlsBackendKind::GnuTLS);
                SC_TEST_EXPECT(automaticBackend.close());

                SC_TEST_EXPECT(expectLinuxHttpsTrustMatrix(report.mapPort(9070), TlsBackendKind::GnuTLS,
                                                           TlsBackendKind::OpenSSL3));
                SC_TEST_EXPECT(expectLinuxHttpsTrustMatrix(report.mapPort(9080), TlsBackendKind::OpenSSL3,
                                                           TlsBackendKind::GnuTLS));
            }
            else
            {
                if (gnuTLSProbe.isInitialized())
                {
                    SC_TEST_EXPECT(gnuTLSProbe.close());
                }
                if (openSSLProbe.isInitialized())
                {
                    SC_TEST_EXPECT(openSSLProbe.close());
                }
            }
        }
#endif

        testFragmentedRecordsAndCloseNotify();

        testEstablishedEofWithoutCloseNotify();

        testHandshakeEofCleanup();

        testClientHandshakeTimeout();

#if SC_PLATFORM_WINDOWS || SC_PLATFORM_APPLE || SC_PLATFORM_LINUX
        if (test_section("server TLS handshake timeout releases connection"))
        {
            SC_TEST_EXPECT(runHttpsServerHandshakeTimeout(report.mapPort(9067)));
        }
#endif

#if SC_PLATFORM_WINDOWS || SC_PLATFORM_APPLE
        if (test_section("native server shutdown cancels active TLS handshake"))
        {
            bool available = false;
            SC_TEST_EXPECT(expectNativeTlsServerAvailability(available));
            if (available)
                SC_TEST_EXPECT(runNativeServerShutdownDuringHandshake(report.mapPort(9076), report.mapPort(9077)));
        }
#endif

        testHandshakeTimerCancellation();

        testSameOriginConnectionReuse();

        testOriginChangeCreatesTlsState();

        testSocketComposition();

        testAttachmentPlaintextRejection();

        testBoundedResponseStreaming();
    }

  private:
#if SC_PLATFORM_WINDOWS || SC_PLATFORM_APPLE || SC_PLATFORM_LINUX
    void checkSystemTrustSuccess(StringSpan url, TlsBackendKind backend, bool expectHttp11Alpn = false)
    {
        SystemTrustHttpsOutcome outcome;
        SC_TEST_EXPECT(runSystemTrustHttpsScenario(url, backend, outcome));
        recordExpectation(url, outcome.clientError);
        SC_TEST_EXPECT(outcome.clientErrors == 0);
        SC_TEST_EXPECT(outcome.responses == 1);
        SC_TEST_EXPECT(outcome.responseCompleted);
        SC_TEST_EXPECT(outcome.usedTls12);
        SC_TEST_EXPECT(expectHttp11Alpn ? outcome.usedHttp11Alpn : outcome.usedNoAlpn);
    }

    Result checkSystemTrustRejection(StringSpan url, TlsBackendKind backend)
    {
        SystemTrustHttpsOutcome outcome;
        SC_TEST_EXPECT(runSystemTrustHttpsScenario(url, backend, outcome));
        SC_TEST_EXPECT(outcome.clientErrors == 1);
        SC_TEST_EXPECT(outcome.responses == 0);
        SC_TEST_EXPECT(not outcome.responseCompleted);
        return outcome.clientError;
    }
#endif

#if SC_PLATFORM_APPLE
    Result checkSecureTransportTrustRejection(uint16_t port, Span<const char> certificate, Span<const char> key,
                                              Span<const char> roots)
    {
        VerifiedHttpsOutcome outcome;
        SC_TEST_EXPECT(runVerifiedHttpsScenario(report.mapPort(port), TlsBackendKind::SecureTransport,
                                                TlsBackendKind::OpenSSL3, certificate, key, roots, outcome));
        SC_TEST_EXPECT(outcome.clientErrors == 1);
        SC_TEST_EXPECT(outcome.responses == 0);
        SC_TEST_EXPECT(outcome.serverRequests == 0);
        SC_TEST_EXPECT(outcome.serverPlaintextBytes == 0);
        SC_TEST_EXPECT(outcome.clientTlsWriteAttempts == 0);
        SC_TEST_EXPECT(outcome.clientTlsWriteBytes == 0);
        SC_TEST_EXPECT(not outcome.responseCompleted);
        return outcome.clientError;
    }
#endif

#if SC_PLATFORM_LINUX
    void checkIndependentServer(uint16_t port, TlsBackendKind backend, int errors,
                                TlsVersion version = TlsVersion::TLS12)
    {
        ProcessEnvironment environment;
        StringSpan         caPath;
        SC_TEST_EXPECT(environment.get("SC_HTTPS_INDEPENDENT_CA_PATH", caPath));
        SC_TEST_EXPECT(runIndependentClientHttpsServer(report.mapPort(port), backend, caPath, errors, 1,
                                                       version == TlsVersion::TLS13, {}, {}, {}, false, nullptr,
                                                       version));
    }
#endif

    bool probeOptionalBackend(TlsBackendKind backend)
    {
        TlsBackendOptions options;
        options.backend = backend;

        TlsBackend probe;
        if (probe.init(options))
        {
            SC_TEST_EXPECT(probe.close());
            return true;
        }
        SC_TEST_EXPECT(not probe.isInitialized());
        return false;
    }

    void testAttachmentPlaintextRejection()
    {
        if (not test_section("adapter destruction preserves HTTPS plaintext rejection"))
            return;

        HttpsServerOptions options;
        options.handshakeTimeout   = TimeMs{100};
        options.tls.maximumVersion = TlsVersion::TLS12;
#if SC_PLATFORM_WINDOWS || SC_PLATFORM_APPLE
        bool available = false;
        SC_TEST_EXPECT(expectNativeTlsServerAvailability(available));
        if (not available)
            return;

        char identity[4096];
        SC_TEST_EXPECT(setDefaultNativeTestIdentity(options, identity));
#if SC_PLATFORM_WINDOWS
        options.backend.backend = TlsBackendKind::Schannel;
#else
        options.backend.backend = TlsBackendKind::SecureTransport;
#endif
#else
        TlsBackend probe;
        Result     probeResult = probe.init(options.backend);
        if (not probeResult)
        {
            SC_TEST_EXPECT(not probe.isInitialized());
            return;
        }
        SC_TEST_EXPECT(probe.close());
        options.tls.certificate.pemCertificateChain = {HttpsTestCertificate, sizeof(HttpsTestCertificate) - 1};
        options.tls.certificate.pemPrivateKey       = {HttpsTestPrivateKey, sizeof(HttpsTestPrivateKey) - 1};
#endif

        using ServerConnection = HttpAsyncConnection<4, 6, 8 * 1024, 8 * 1024>;
        static ServerConnection serverStorage[1];

        static HttpsServerConnection tlsStorage[1];

        HttpAsyncServer server;
        SC_TEST_EXPECT(server.init(Span<ServerConnection>(serverStorage)));

        HttpsServerTransport active;
        active.setOptions(options);
        {
            HttpsServerTransport failed;
            HttpsServerOptions   invalid = options;
#if SC_PLATFORM_WINDOWS || SC_PLATFORM_APPLE
            invalid.tls.pkcs12Identity.password = "wrong-password";
#else
            invalid.tls.certificate.pemPrivateKey = {"not a private key", sizeof("not a private key") - 1};
#endif
            failed.setOptions(invalid);
            SC_TEST_EXPECT(not failed.init(server, tlsStorage));
            int rollbackOwner = 0;
            SC_TEST_EXPECT(server.claimTransport(&rollbackOwner));
            SC_TEST_EXPECT(server.releaseTransport(&rollbackOwner));
            SC_TEST_EXPECT(active.init(server, tlsStorage));
        }
        SC_TEST_EXPECT(active.close());
        {
            HttpsServerTransport previous;
            previous.setOptions(options);
            SC_TEST_EXPECT(previous.init(server, tlsStorage));
            SC_TEST_EXPECT(previous.close());
            SC_TEST_EXPECT(active.init(server, tlsStorage));
        }
        {
            HttpsServerTransport rejected;
            rejected.setOptions(options);
            SC_TEST_EXPECT(
                rejected.init(server, tlsStorage).isError(HttpResultCategory, HttpError::TransportAlreadyClaimed));
        }

        AsyncEventLoop loop;
        SC_TEST_EXPECT(createHttpsTestEventLoop(loop));
        static HttpAsyncClientConnection<4, 6, 8 * 1024, 8 * 1024> clientStorage;

        HttpAsyncClient client;
        SC_TEST_EXPECT(client.init(clientStorage));

        struct Context
        {
            HttpAsyncServer* server = nullptr;
            AsyncEventLoop*  loop   = nullptr;
            AsyncLoopTimeout stopTimer;

            int requests     = 0;
            int responses    = 0;
            int serverErrors = 0;
            int clientErrors = 0;

            Result scheduleStop()
            {
                if (not stopTimer.isFree())
                    return Result(true);
                stopTimer.callback.bind<Context, &Context::onStop>(*this);
                return stopTimer.start(*loop, TimeMs{0});
            }

            void onStop(AsyncLoopTimeout::Result&)
            {
                if (server->isStarted())
                    SC_ASSERT_RELEASE(server->stop());
            }
        } context;
        context.server   = &server;
        context.loop     = &loop;
        server.onRequest = [this, &context](HttpConnection& connection)
        {
            context.requests++;
            SC_TEST_EXPECT(connection.response.sendBody(200, "CONTROL"));
        };
        server.onError = [this, &context](Result result)
        {
            SC_TEST_EXPECT(not result);
            context.serverErrors++;
            SC_TEST_EXPECT(context.scheduleStop());
        };
        client.onResponse = [this, &context](HttpAsyncClientResponse& response)
        {
            context.responses++;
            SC_TEST_EXPECT(response.getParser().statusCode == 200);
            SC_TEST_EXPECT(context.scheduleStop());
        };
        client.onError = [this, &context](Result result)
        {
            SC_TEST_EXPECT(not result);
            context.clientErrors++;
            SC_TEST_EXPECT(context.scheduleStop());
        };
        AsyncLoopTimeout timeout;
        timeout.callback = [](AsyncLoopTimeout::Result&)
        { SC_TESTING_ASSERT_RELEASE("HTTPS plaintext rejection timed out" and false); };
        SC_TEST_EXPECT(timeout.start(loop, TimeMs{3000}));
        loop.excludeFromActiveCount(timeout);

        String         url     = StringEncoding::Ascii;
        const uint16_t tlsPort = report.mapPort(9098);
        SC_TEST_EXPECT(server.start(loop, "127.0.0.1", tlsPort));
        SC_TEST_EXPECT(StringBuilder::format(url, "http://127.0.0.1:{}/", tlsPort));
        SC_TEST_EXPECT(client.get(loop, url.view()));
        SC_TEST_EXPECT(loop.run());
        SC_TEST_EXPECT(context.requests == 0);
        SC_TEST_EXPECT(context.responses == 0);
        SC_TEST_EXPECT(context.serverErrors == 1);
        SC_TEST_EXPECT(context.clientErrors == 1);
        SC_TEST_EXPECT(client.close());
        SC_TEST_EXPECT(server.close());
        SC_TEST_EXPECT(loop.run());
        SC_TEST_EXPECT(active.close());

        const uint16_t plainPort = report.mapPort(9099);
        SC_TEST_EXPECT(server.init(Span<ServerConnection>(serverStorage)));
        SC_TEST_EXPECT(server.start(loop, "127.0.0.1", plainPort));
        SC_TEST_EXPECT(StringBuilder::format(url, "http://127.0.0.1:{}/", plainPort));
        SC_TEST_EXPECT(client.get(loop, url.view()));
        SC_TEST_EXPECT(loop.run());
        SC_TEST_EXPECT(context.requests == 1);
        SC_TEST_EXPECT(context.responses == 1);
        SC_TEST_EXPECT(context.serverErrors == 1);
        SC_TEST_EXPECT(context.clientErrors == 1);
        SC_TEST_EXPECT(client.close());
        SC_TEST_EXPECT(server.close());
        SC_TEST_EXPECT(loop.run());
        SC_TEST_EXPECT(loop.close());
    }

    void testSameOriginConnectionReuse()
    {
        if (test_section("same-origin requests reuse a TLS connection"))
        {
            checkSameOriginReuse(false);
        }
        if (test_section("TLS policy changes reject active connection reuse"))
        {
            checkSameOriginReuse(true);
        }
    }

    void checkSameOriginReuse(bool changePolicy)
    {
        if (not probeOptionalBackend(TlsBackendKind::OpenSSL3))
            return;

        const uint16_t        tcpPort = report.mapPort(changePolicy ? 9066 : 9053);
        HttpsPeerThreadParams params;
        SC_TEST_EXPECT(params.listen(tcpPort));
        params.expectedRequests               = changePolicy ? 1 : 2;
        params.keepAliveSingleResponse        = changePolicy;
        params.holdAfterResponsesMilliseconds = changePolicy ? 250 : 0;

        Thread peerThread;
        auto   runPeer = [&params](Thread& thread)
        {
            thread.setThreadName(SC_NATIVE_STR("HttpsKeepAlivePeer"));
            params.result = runOpenSSLHttpPeer(
                params.server, params.family, params.expectedRequests, params.maximumWriteSize, params.maximumReadSize,
                params.keepAliveSingleResponse, params.sendCloseNotify, params.holdAfterResponsesMilliseconds);
        };
        SC_TEST_EXPECT(peerThread.start(runPeer));

        AsyncEventLoop loop;
        SC_TEST_EXPECT(createHttpsTestEventLoop(loop));

        static HttpAsyncClientConnection<4, 6, 8 * 1024, 8 * 1024> clientStorage;
        HttpAsyncClient                                            client;
        SC_TEST_EXPECT(client.init(clientStorage));

        HttpsClientOptions options;
        options.backend.backend = TlsBackendKind::OpenSSL3;
        options.tls.verifyMode  = TlsVerifyMode::InsecureNoVerify;

        static HttpsClientTransport transport;
        transport.setOptions(options);
        SC_TEST_EXPECT(transport.init(client));

        char               bodyStorage[64];
        HttpsBodyCollector collector;
        collector.storage = bodyStorage;

        AsyncLoopTimeout deferredRequest;
        String           url = StringEncoding::Ascii;
        SC_TEST_EXPECT(StringBuilder::format(url, "https://127.0.0.1:{}/", tcpPort));

        struct Context
        {
            HttpsTest&            test;
            HttpAsyncClient&      client;
            HttpsClientTransport& transport;
            HttpsClientOptions&   options;
            HttpsBodyCollector&   collector;
            AsyncEventLoop&       loop;
            AsyncLoopTimeout&     deferredRequest;
            String&               url;
            bool                  changePolicy;

            int  completions = 0;
            bool rejected    = false;

            void onDeferred(AsyncLoopTimeout::Result&)
            {
                if (changePolicy)
                {
                    options.tls.minimumVersion = TlsVersion::TLS13;
                    transport.setOptions(options);
                    const Result result = client.get(loop, url.view(), true);
                    rejected            = test.recordExpectation(
                        "changed TLS policy rejects reuse",
                        result.isError(HttpsResultCategory,
                                                  HttpsError::ClientTransportOptionsChangedWhileTLSConnectionActive));
                    test.recordExpectation("close client after policy rejection", client.close());
                }
                else
                {
                    test.recordExpectation("second HTTPS keep-alive request", client.get(loop, url.view(), true));
                }
            }

            void onBodyEnd(HttpAsyncClientResponse& response)
            {
                completions++;
                if (not changePolicy)
                {
                    test.recordExpectation("HTTPS keep-alive status", response.getParser().statusCode == 200);
                    if (completions == 1)
                    {
                        test.recordExpectation("HTTPS keep-alive first body",
                                               bytesEqual(collector.view(), {"FIRST", 5}));
                    }
                    else
                    {
                        test.recordExpectation("HTTPS keep-alive second body",
                                               bytesEqual(collector.view(), {"SECOND", 6}));
                        return;
                    }
                }
                deferredRequest.callback.bind<Context, &Context::onDeferred>(*this);
                test.recordExpectation("schedule second HTTPS request", deferredRequest.start(loop, TimeMs{0}));
            }
        } context{*this, client, transport, options, collector, loop, deferredRequest, url, changePolicy};

        client.onResponse = [&](HttpAsyncClientResponse& response)
        {
            collector.attach(response, {[&context](HttpAsyncClientResponse& completedResponse)
                                        { context.onBodyEnd(completedResponse); }});
        };
        client.onError = [&](Result result)
        {
            if (changePolicy)
                SC_TEST_EXPECT(false);
            else
                SC_TEST_EXPECT(result);
        };

        AsyncLoopTimeout timeout;
        timeout.callback = [](AsyncLoopTimeout::Result&)
        { SC_TESTING_ASSERT_RELEASE("HttpsTest keep-alive timed out" and false); };
        SC_TEST_EXPECT(timeout.start(loop, TimeMs{2000}));
        loop.excludeFromActiveCount(timeout);

        SC_TEST_EXPECT(client.get(loop, url.view(), true));
        SC_TEST_EXPECT(loop.run());

        SC_TEST_EXPECT(collector.valid);
        SC_TEST_EXPECT(collector.ended);
        if (changePolicy)
        {
            SC_TEST_EXPECT(context.rejected);
            SC_TEST_EXPECT(not transport.isActive());
        }
        else
        {
            SC_TEST_EXPECT(context.completions == 2);
            SC_TEST_EXPECT(client.close());
        }

        SC_TEST_EXPECT(transport.close());
        SC_TEST_EXPECT(peerThread.join());
        SC_TEST_EXPECT(params.result);
        SC_TEST_EXPECT(params.server.close());
        SC_TEST_EXPECT(loop.close());
    }

    void testOriginChangeCreatesTlsState()
    {
        if (test_section("origin changes create newly verified TLS state"))
        {
            if (probeOptionalBackend(TlsBackendKind::OpenSSL3))
            {
                AsyncEventLoop loop;
                SC_TEST_EXPECT(createHttpsTestEventLoop(loop));

                char       resolvedAddressStorage[256] = {};
                Span<char> resolvedAddress             = resolvedAddressStorage;
                SC_TEST_EXPECT(SocketDNS::resolveDNS("localhost", resolvedAddress));
                StringSpan serverAddress(resolvedAddress, true, StringEncoding::Ascii);

                using ServerConnection = HttpAsyncConnection<4, 6, 8 * 1024, 8 * 1024>;
                static ServerConnection firstServerConnections[1];
                static ServerConnection secondServerConnections[1];

                HttpAsyncServer firstServer;
                HttpAsyncServer secondServer;

                static HttpsServerConnection firstTlsConnections[1];
                static HttpsServerConnection secondTlsConnections[1];

                HttpsServerTransport firstServerTransport;
                HttpsServerTransport secondServerTransport;

                HttpsServerOptions serverOptions;
                serverOptions.backend.backend                     = TlsBackendKind::OpenSSL3;
                serverOptions.tls.certificate.pemCertificateChain = {HttpsTestCertificate,
                                                                     sizeof(HttpsTestCertificate) - 1};
                serverOptions.tls.certificate.pemPrivateKey = {HttpsTestPrivateKey, sizeof(HttpsTestPrivateKey) - 1};

                const uint16_t firstPort  = report.mapPort(9055);
                const uint16_t secondPort = report.mapPort(9056);

                SC_TEST_EXPECT(firstServer.init(Span<ServerConnection>(firstServerConnections)));
                SC_TEST_EXPECT(secondServer.init(Span<ServerConnection>(secondServerConnections)));

                firstServerTransport.setOptions(serverOptions);
                secondServerTransport.setOptions(serverOptions);
                SC_TEST_EXPECT(firstServerTransport.init(firstServer, firstTlsConnections));
                SC_TEST_EXPECT(secondServerTransport.init(secondServer, secondTlsConnections));

                SC_TEST_EXPECT(firstServer.start(loop, serverAddress, firstPort));
                SC_TEST_EXPECT(secondServer.start(loop, serverAddress, secondPort));

                int firstRequests     = 0;
                int secondRequests    = 0;
                firstServer.onRequest = [&](HttpConnection& connection)
                {
                    firstRequests++;
                    SC_TEST_EXPECT(connection.response.sendBody(200, "FIRST"));
                };
                secondServer.onRequest = [&](HttpConnection& connection)
                {
                    secondRequests++;
                    SC_TEST_EXPECT(connection.response.sendBody(200, "SECOND"));
                };
                firstServer.onError  = [&](Result result) { recordExpectation("first HTTPS server", result); };
                secondServer.onError = [&](Result result) { recordExpectation("second HTTPS server", result); };

                static HttpAsyncClientConnection<4, 6, 8 * 1024, 8 * 1024> clientStorage;

                HttpAsyncClient client;
                SC_TEST_EXPECT(client.init(clientStorage));

                HttpsClientOptions clientOptions;
                clientOptions.backend.backend    = TlsBackendKind::OpenSSL3;
                clientOptions.tls.verifyMode     = TlsVerifyMode::VerifyPeer;
                clientOptions.tls.caCertificates = {HttpsTestCertificate, sizeof(HttpsTestCertificate) - 1};

                static HttpsClientTransport clientTransport;
                clientTransport.setOptions(clientOptions);
                SC_TEST_EXPECT(clientTransport.init(client));

                char               bodyStorage[64];
                HttpsBodyCollector collector;
                collector.storage = bodyStorage;

                String firstURL  = StringEncoding::Ascii;
                String secondURL = StringEncoding::Ascii;
                SC_TEST_EXPECT(StringBuilder::format(firstURL, "https://localhost:{}/", firstPort));
                SC_TEST_EXPECT(StringBuilder::format(secondURL, "https://localhost:{}/", secondPort));

                AsyncLoopTimeout deferredRequest;
                AsyncLoopTimeout completionStop;
                struct Context
                {
                    HttpsTest*          test            = nullptr;
                    HttpAsyncClient*    client          = nullptr;
                    HttpsBodyCollector* collector       = nullptr;
                    AsyncEventLoop*     loop            = nullptr;
                    AsyncLoopTimeout*   deferredRequest = nullptr;
                    AsyncLoopTimeout*   completionStop  = nullptr;
                    String*             secondURL       = nullptr;
                    HttpAsyncServer*    firstServer     = nullptr;
                    HttpAsyncServer*    secondServer    = nullptr;
                    int                 completions     = 0;
                    bool                timedOut        = false;

                    Result scheduleSecondRequest()
                    {
                        deferredRequest->callback.bind<Context, &Context::onDeferred>(*this);
                        return deferredRequest->start(*loop, TimeMs{0});
                    }

                    Result scheduleStop()
                    {
                        completionStop->callback.bind<Context, &Context::onDeferredStop>(*this);
                        return completionStop->start(*loop, TimeMs{0});
                    }

                    void onDeferred(AsyncLoopTimeout::Result&)
                    {
                        test->recordExpectation("different-origin HTTPS request",
                                                client->get(*loop, secondURL->view(), true));
                    }

                    void onDeferredStop(AsyncLoopTimeout::Result&) { loop->interrupt(); }

                    void onTimeout(AsyncLoopTimeout::Result&)
                    {
                        timedOut = true;
                        (void)client->close();
                        (void)firstServer->stop();
                        (void)secondServer->stop();
                        loop->interrupt();
                    }

                    void onBodyEnd(HttpAsyncClientResponse& response)
                    {
                        completions++;
                        test->recordExpectation("different-origin HTTPS status",
                                                response.getParser().statusCode == 200);
                        if (completions == 1)
                        {
                            test->recordExpectation("first HTTPS origin body",
                                                    bytesEqual(collector->view(), {"FIRST", 5}));
                            test->recordExpectation("different-origin HTTPS schedule", scheduleSecondRequest());
                        }
                        else
                        {
                            test->recordExpectation("second HTTPS origin body",
                                                    bytesEqual(collector->view(), {"SECOND", 6}));
                            test->recordExpectation("different-origin HTTPS stop schedule", scheduleStop());
                        }
                    }
                } context;

                context.test            = this;
                context.client          = &client;
                context.collector       = &collector;
                context.loop            = &loop;
                context.deferredRequest = &deferredRequest;
                context.completionStop  = &completionStop;
                context.secondURL       = &secondURL;
                context.firstServer     = &firstServer;
                context.secondServer    = &secondServer;

                client.onResponse = [&](HttpAsyncClientResponse& response)
                {
                    collector.attach(response, {[&context](HttpAsyncClientResponse& completedResponse)
                                                { context.onBodyEnd(completedResponse); }});
                };
                client.onError = [&](Result result) { recordExpectation("HTTPS client", result); };

                AsyncLoopTimeout timeout;
                timeout.callback.bind<Context, &Context::onTimeout>(context);
                SC_TEST_EXPECT(timeout.start(loop, TimeMs{3000}));
                loop.excludeFromActiveCount(timeout);

                SC_TEST_EXPECT(client.get(loop, firstURL.view(), true));
                SC_TEST_EXPECT(loop.run());

                SC_TEST_EXPECT(not context.timedOut);
                SC_TEST_EXPECT(context.completions == 2);
                SC_TEST_EXPECT(firstRequests == 1);
                SC_TEST_EXPECT(secondRequests == 1);
                SC_TEST_EXPECT(collector.valid);
                SC_TEST_EXPECT(collector.ended);

                SC_TEST_EXPECT(client.close());
                SC_TEST_EXPECT(firstServer.stop());
                SC_TEST_EXPECT(secondServer.stop());
                SC_TEST_EXPECT(loop.run());
                SC_TEST_EXPECT(clientTransport.close());
                SC_TEST_EXPECT(firstServer.close());
                SC_TEST_EXPECT(secondServer.close());
                SC_TEST_EXPECT(firstServerTransport.close());
                SC_TEST_EXPECT(secondServerTransport.close());
                SC_TEST_EXPECT(loop.close());
            }
        }
    }

    void testSocketComposition()
    {
        if (test_section("client and server compose over a real socket"))
        {
            if (probeOptionalBackend(TlsBackendKind::OpenSSL3))
            {
                AsyncEventLoop loop;
                SC_TEST_EXPECT(createHttpsTestEventLoop(loop));

                using ServerConnection = HttpAsyncConnection<4, 6, 8 * 1024, 8 * 1024>;
                static ServerConnection serverConnections[1];

                HttpAsyncServer server;

                static HttpsServerConnection serverTlsConnections[1];

                HttpsServerTransport serverTransport;

                StringSpan httpProtocols[] = {"http/1.1"};

                HttpsServerOptions serverOptions;
                serverOptions.backend.backend                     = TlsBackendKind::OpenSSL3;
                serverOptions.tls.certificate.pemCertificateChain = {HttpsTestCertificate,
                                                                     sizeof(HttpsTestCertificate) - 1};
                serverOptions.tls.certificate.pemPrivateKey = {HttpsTestPrivateKey, sizeof(HttpsTestPrivateKey) - 1};
                serverOptions.tls.alpnProtocols             = httpProtocols;

                const uint16_t tcpPort = report.mapPort(9054);
                SC_TEST_EXPECT(server.init(Span<ServerConnection>(serverConnections)));
                serverTransport.setOptions(serverOptions);
                SC_TEST_EXPECT(serverTransport.init(server, serverTlsConnections));

                StringSpan stagedProtocols[]    = {"h2"};
                serverOptions.tls.alpnProtocols = stagedProtocols;
                serverTransport.setOptions(serverOptions);
                SC_TEST_EXPECT(server.start(loop, "127.0.0.1", tcpPort));

                struct ServerMetadataContext
                {
                    HttpsTest*            test      = nullptr;
                    HttpsServerTransport* transport = nullptr;
                    HttpConnection*       slot      = nullptr;

                    TlsVersion expectedVersion = TlsVersion::TLS13;

                    int requests = 0;
                    int errors   = 0;

                    bool freshPeer   = false;
                    bool expectAbort = false;

                    void onRequest(HttpConnection& connection)
                    {
                        ++requests;
                        const auto* info = transport->getTlsInfo(connection);
                        test->recordExpectation("server metadata on each request", info != nullptr);
                        if (info != nullptr)
                            test->recordExpectation("current peer TLS metadata",
                                                    info->negotiatedVersion == expectedVersion and
                                                        info->applicationProtocol == "http/1.1" and
                                                        not info->cipherName.isEmpty());
                        test->recordExpectation("keepalive versus fresh HTTP peer",
                                                connection.requestCount ==
                                                    static_cast<uint32_t>(freshPeer ? 0 : requests - 1));
                        test->recordExpectation("HTTPS response", connection.response.sendBody(200, "HTTPS"));
                    }

                    void onError(Result result)
                    {
                        ++errors;
                        bool aborted = result.isError(
                            TlsResultCategory, TlsError::AsyncDecryptStreamEncryptedStreamEndedWithoutCloseNotify);
#if SC_PLATFORM_WINDOWS
                        // IOCP can report the aborted connection as a failed receive instead of EOF.
                        aborted = aborted or result.isError(AsyncResultCategory, AsyncError::SocketReceiveFailed);
#endif
                        test->recordExpectation("intentional first-peer abort", expectAbort and aborted);
                        test->recordExpectation("metadata unavailable from TLS error callback",
                                                transport->getTlsInfo(*slot) == nullptr);
                    }
                } metadata;
                metadata.test      = this;
                metadata.transport = &serverTransport;
                metadata.slot      = &serverConnections[0];
                server.onRequest.bind<ServerMetadataContext, &ServerMetadataContext::onRequest>(metadata);
                server.onError.bind<ServerMetadataContext, &ServerMetadataContext::onError>(metadata);

                static HttpAsyncClientConnection<4, 6, 8 * 1024, 8 * 1024> clientStorage;

                HttpAsyncClient client;
                SC_TEST_EXPECT(client.init(clientStorage));

                HttpsClientOptions clientOptions;
                clientOptions.backend.backend    = TlsBackendKind::OpenSSL3;
                clientOptions.tls.verifyMode     = TlsVerifyMode::InsecureNoVerify;
                clientOptions.tls.alpnProtocols  = httpProtocols;
                clientOptions.tls.minimumVersion = TlsVersion::TLS13;
                clientOptions.tls.maximumVersion = TlsVersion::TLS13;

                static HttpsClientTransport clientTransport;
                clientTransport.setOptions(clientOptions);
                SC_TEST_EXPECT(clientTransport.init(client));

                char               bodyStorage[64];
                HttpsBodyCollector collector;
                collector.storage = bodyStorage;

                AsyncLoopTimeout deferredRequest;
                AsyncLoopTimeout completionStop;
                String           url = StringEncoding::Ascii;
                SC_TEST_EXPECT(StringBuilder::format(url, "https://127.0.0.1:{}/", tcpPort));

                struct Context
                {
                    HttpsTest*            test            = nullptr;
                    HttpAsyncClient*      client          = nullptr;
                    HttpsBodyCollector*   collector       = nullptr;
                    HttpsClientTransport* clientTransport = nullptr;
                    AsyncEventLoop*       loop            = nullptr;
                    AsyncLoopTimeout*     deferredRequest = nullptr;
                    AsyncLoopTimeout*     completionStop  = nullptr;
                    String*               url             = nullptr;
                    int                   completions     = 0;
                    bool                  timedOut        = false;

                    Result scheduleSecondRequest()
                    {
                        deferredRequest->callback.bind<Context, &Context::onDeferred>(*this);
                        return deferredRequest->start(*loop, TimeMs{0});
                    }

                    Result scheduleStop()
                    {
                        completionStop->callback.bind<Context, &Context::onDeferredStop>(*this);
                        return completionStop->start(*loop, TimeMs{0});
                    }

                    void onDeferred(AsyncLoopTimeout::Result&)
                    {
                        test->recordExpectation("second in-process HTTPS request",
                                                client->get(*loop, url->view(), true));
                    }

                    void onDeferredStop(AsyncLoopTimeout::Result&) { loop->interrupt(); }

                    void onTimeout(AsyncLoopTimeout::Result&)
                    {
                        timedOut = true;
                        loop->interrupt();
                    }

                    void onBodyEnd(HttpAsyncClientResponse& response)
                    {
                        completions++;
                        test->recordExpectation("HTTPS server status", response.getParser().statusCode == 200);
                        test->recordExpectation("HTTPS server body", bytesEqual(collector->view(), {"HTTPS", 5}));
                        test->recordExpectation("HTTPS client TLS active", clientTransport->isActive());
                        test->recordExpectation("HTTPS client ALPN",
                                                clientTransport->getTlsInfo().applicationProtocol == "http/1.1");
                        if (completions == 1)
                        {
                            test->recordExpectation("second in-process HTTPS schedule", scheduleSecondRequest());
                        }
                        else
                        {
                            test->recordExpectation("in-process HTTPS stop schedule", scheduleStop());
                        }
                    }
                } context;

                context.test            = this;
                context.client          = &client;
                context.collector       = &collector;
                context.clientTransport = &clientTransport;
                context.loop            = &loop;
                context.deferredRequest = &deferredRequest;
                context.completionStop  = &completionStop;
                context.url             = &url;

                client.onResponse = [&context](HttpAsyncClientResponse& response)
                {
                    context.collector->attach(response, {[&context](HttpAsyncClientResponse& completedResponse)
                                                         { context.onBodyEnd(completedResponse); }});
                };
                client.onError = [&](Result result) { SC_TEST_EXPECT(result); };

                AsyncLoopTimeout timeout;
                timeout.callback.bind<Context, &Context::onTimeout>(context);
                SC_TEST_EXPECT(timeout.start(loop, TimeMs{2000}));
                loop.excludeFromActiveCount(timeout);

                SC_TEST_EXPECT(client.get(loop, url.view(), true));
                SC_TEST_EXPECT(loop.run());

                SC_TEST_EXPECT(not context.timedOut);
                SC_TEST_EXPECT(context.completions == 2);
                SC_TEST_EXPECT(metadata.requests == 2);
                SC_TEST_EXPECT(metadata.errors == 0);
                SC_TEST_EXPECT(collector.valid);
                SC_TEST_EXPECT(collector.ended);

                metadata.expectAbort = true;
                SC_TEST_EXPECT(client.close());
                static HttpAsyncClientConnection<4, 6, 8 * 1024, 8 * 1024> nextStorage;
                HttpAsyncClient                                            nextClient;
                SC_TEST_EXPECT(nextClient.init(nextStorage));
                static HttpsClientTransport nextTransport;
                clientOptions.tls.minimumVersion = TlsVersion::TLS12;
                clientOptions.tls.maximumVersion = TlsVersion::TLS12;
                nextTransport.setOptions(clientOptions);
                SC_TEST_EXPECT(nextTransport.init(nextClient));
                context.clientTransport = &nextTransport;
                nextClient.onResponse   = [&context](HttpAsyncClientResponse& response)
                {
                    context.collector->attach(response, {[&context](HttpAsyncClientResponse& completedResponse)
                                                         { context.onBodyEnd(completedResponse); }});
                };
                nextClient.onError       = [this](Result result) { recordExpectation("fresh HTTPS peer", result); };
                metadata.expectedVersion = TlsVersion::TLS12;
                metadata.freshPeer       = true;
                struct FreshPeerContext
                {
                    ServerMetadataContext* metadata   = nullptr;
                    HttpsTest*             test       = nullptr;
                    HttpAsyncServer*       server     = nullptr;
                    HttpAsyncClient*       client     = nullptr;
                    HttpsServerTransport*  transport  = nullptr;
                    HttpConnection*        connection = nullptr;
                    AsyncEventLoop*        loop       = nullptr;
                    String*                url        = nullptr;
                    AsyncLoopTimeout       retry;

                    void onRetry(AsyncLoopTimeout::Result&)
                    {
                        if (server->getConnections().getNumActiveConnections() != 0)
                        {
                            test->recordExpectation("wait for first peer quiescence", retry.start(*loop, TimeMs{1}));
                            return;
                        }
                        metadata->expectAbort = false;
                        test->recordExpectation("no stale metadata between peers",
                                                transport->getTlsInfo(*connection) == nullptr);
                        test->recordExpectation("fresh peer on reused slot", client->get(*loop, url->view(), true));
                    }
                } fresh;
                fresh.metadata   = &metadata;
                fresh.test       = this;
                fresh.server     = &server;
                fresh.client     = &nextClient;
                fresh.transport  = &serverTransport;
                fresh.connection = &serverConnections[0];
                fresh.loop       = &loop;
                fresh.url        = &url;
                fresh.retry.callback.bind<FreshPeerContext, &FreshPeerContext::onRetry>(fresh);
                SC_TEST_EXPECT(fresh.retry.start(loop, TimeMs{0}));
                SC_TEST_EXPECT(loop.run());
                SC_TEST_EXPECT(not context.timedOut);
                SC_TEST_EXPECT(context.completions == 3 and metadata.requests == 3);
                SC_TEST_EXPECT(metadata.errors == 1);
                SC_TEST_EXPECT(fresh.retry.unschedule(loop));
                SC_TEST_EXPECT(timeout.unschedule(loop));
                SC_TEST_EXPECT(nextClient.close());
                SC_TEST_EXPECT(server.stop());
                SC_TEST_EXPECT(server.close());
                SC_TEST_EXPECT(loop.run());
                SC_TEST_EXPECT(serverTransport.getTlsInfo(serverConnections[0]) == nullptr);
                SC_TEST_EXPECT(clientTransport.close());
                SC_TEST_EXPECT(nextTransport.close());
                SC_TEST_EXPECT(serverTransport.close());
                SC_TEST_EXPECT(loop.close());
            }
        }
    }

    void testBoundedResponseStreaming()
    {
        if (test_section("bounded buffers stream a response without truncation"))
        {
            if (probeOptionalBackend(TlsBackendKind::OpenSSL3))
            {
                AsyncEventLoop loop;
                SC_TEST_EXPECT(createHttpsTestEventLoop(loop));

                using ServerConnection = HttpAsyncConnection<3, 2, 1024, 768>;
                static ServerConnection serverConnections[1];

                HttpAsyncServer server;

                static HttpsServerConnection serverTlsConnections[1];

                HttpsServerTransport serverTransport;

                HttpsServerOptions serverOptions;
                serverOptions.backend.backend                     = TlsBackendKind::OpenSSL3;
                serverOptions.tls.certificate.pemCertificateChain = {HttpsTestCertificate,
                                                                     sizeof(HttpsTestCertificate) - 1};
                serverOptions.tls.certificate.pemPrivateKey = {HttpsTestPrivateKey, sizeof(HttpsTestPrivateKey) - 1};

                const uint16_t tcpPort = report.mapPort(9058);
                SC_TEST_EXPECT(server.init(Span<ServerConnection>(serverConnections)));
                server.setMaxRequestsPerConnection(1);
                serverTransport.setOptions(serverOptions);
                SC_TEST_EXPECT(serverTransport.init(server, serverTlsConnections));
                SC_TEST_EXPECT(server.start(loop, "127.0.0.1", tcpPort));

                char responseBody[16 * 1024];
                for (size_t idx = 0; idx < sizeof(responseBody); ++idx)
                {
                    responseBody[idx] = static_cast<char>('A' + idx % 23);
                }
                const StringSpan responseBodyView({responseBody, sizeof(responseBody)}, false, StringEncoding::Ascii);

                server.onRequest = [&](HttpConnection& connection)
                { SC_TEST_EXPECT(connection.response.sendBody(200, responseBodyView)); };
                server.onError = [&](Result result) { SC_TEST_EXPECT(result); };

                static HttpAsyncClientConnection<3, 2, 1024, 768> clientStorage;

                HttpAsyncClient client;
                SC_TEST_EXPECT(client.init(clientStorage));

                HttpsClientOptions clientOptions;
                clientOptions.backend.backend = TlsBackendKind::OpenSSL3;
                clientOptions.tls.verifyMode  = TlsVerifyMode::InsecureNoVerify;

                static HttpsClientTransport clientTransport;
                clientTransport.setOptions(clientOptions);
                SC_TEST_EXPECT(clientTransport.init(client));

                char               collectedBody[sizeof(responseBody)];
                HttpsBodyCollector collector;
                collector.storage = collectedBody;

                AsyncLoopTimeout completionPoll;

                struct Context
                {
                    HttpsTest*            test            = nullptr;
                    AsyncEventLoop*       loop            = nullptr;
                    HttpAsyncClient*      client          = nullptr;
                    HttpAsyncServer*      server          = nullptr;
                    HttpsClientTransport* clientTransport = nullptr;
                    HttpsBodyCollector*   collector       = nullptr;
                    AsyncLoopTimeout*     completionPoll  = nullptr;
                    Span<const char>      expectedBody;
                    int                   pollAttempts = 0;
                    bool                  timedOut     = false;

                    Result scheduleCompletionPoll()
                    {
                        completionPoll->callback.bind<Context, &Context::onCompletionPoll>(*this);
                        return completionPoll->start(*loop, TimeMs{1});
                    }

                    void onCompletionPoll(AsyncLoopTimeout::Result&)
                    {
                        pollAttempts++;
                        if (clientTransport->isActive() and pollAttempts < 200)
                        {
                            test->recordExpectation("bounded HTTPS completion poll", scheduleCompletionPoll());
                            return;
                        }
                        test->recordExpectation("bounded HTTPS terminal TLS shutdown", not clientTransport->isActive());
                        test->recordExpectation("bounded HTTPS server stop", server->stop());
                    }

                    void onTimeout(AsyncLoopTimeout::Result&)
                    {
                        timedOut = true;
                        (void)client->close();
                        (void)server->stop();
                        loop->interrupt();
                    }

                    void onBodyEnd(HttpAsyncClientResponse& response)
                    {
                        test->recordExpectation("bounded HTTPS response status",
                                                response.getParser().statusCode == 200);
                        test->recordExpectation("bounded HTTPS response body",
                                                bytesEqual(collector->view(), expectedBody));
                        test->recordExpectation("bounded HTTPS completion schedule", scheduleCompletionPoll());
                    }
                } context;

                context.test            = this;
                context.loop            = &loop;
                context.client          = &client;
                context.server          = &server;
                context.clientTransport = &clientTransport;
                context.collector       = &collector;
                context.completionPoll  = &completionPoll;
                context.expectedBody    = responseBodyView.toCharSpan();

                client.onResponse = [&context](HttpAsyncClientResponse& response)
                {
                    context.collector->attach(response, {[&context](HttpAsyncClientResponse& completedResponse)
                                                         { context.onBodyEnd(completedResponse); }});
                };
                client.onError = [&](Result result) { SC_TEST_EXPECT(result); };

                AsyncLoopTimeout timeout;
                timeout.callback.bind<Context, &Context::onTimeout>(context);
                SC_TEST_EXPECT(timeout.start(loop, TimeMs{3000}));
                loop.excludeFromActiveCount(timeout);

                String url = StringEncoding::Ascii;
                SC_TEST_EXPECT(StringBuilder::format(url, "https://127.0.0.1:{}/", tcpPort));
                SC_TEST_EXPECT(client.get(loop, url.view(), true));
                SC_TEST_EXPECT(loop.run());

                SC_TEST_EXPECT(collector.valid);
                SC_TEST_EXPECT(collector.ended);
                SC_TEST_EXPECT(not context.timedOut);
                SC_TEST_EXPECT(not clientTransport.isActive());

                SC_TEST_EXPECT(client.close());
                SC_TEST_EXPECT(server.close());
                SC_TEST_EXPECT(loop.run());
                SC_TEST_EXPECT(clientTransport.close());
                SC_TEST_EXPECT(serverTransport.close());
                SC_TEST_EXPECT(loop.close());
            }
        }
    }

    void testFragmentedRecordsAndCloseNotify()
    {
        if (test_section("client handles fragmented TLS records and close notify"))
            checkPeerShutdown(false);
    }

    void testEstablishedEofWithoutCloseNotify()
    {
        if (test_section("established TLS EOF without close notify reports truncation"))
            checkPeerShutdown(true);
    }

    void checkPeerShutdown(bool truncate)
    {
        if (probeOptionalBackend(TlsBackendKind::OpenSSL3))
        {
            const uint16_t        tcpPort = report.mapPort(truncate ? 9060 : 9052);
            HttpsPeerThreadParams params;
            SC_TEST_EXPECT(params.listen(tcpPort));

            params.keepAliveSingleResponse = true;
            if (not truncate)
            {
                params.maximumWriteSize = 7;
                params.maximumReadSize  = 5;
                params.sendCloseNotify  = true;
            }

            Thread peerThread;
            auto   peerThreadFunction = [&params, truncate](Thread& thread)
            {
                thread.setThreadName(SC_NATIVE_STR("HttpsCloseNotifyPeer"));
                params.result = runOpenSSLHttpPeer(params.server, params.family, params.expectedRequests,
                                                   params.maximumWriteSize, params.maximumReadSize,
                                                   params.keepAliveSingleResponse, params.sendCloseNotify, 0, truncate);
            };
            SC_TEST_EXPECT(peerThread.start(peerThreadFunction));

            AsyncEventLoop loop;
            SC_TEST_EXPECT(createHttpsTestEventLoop(loop));

            static HttpAsyncClientConnection<4, 6, 8 * 1024, 8 * 1024> clientStorage;

            HttpAsyncClient client;
            SC_TEST_EXPECT(client.init(clientStorage));

            HttpsClientOptions options;
            options.backend.backend = TlsBackendKind::Auto;
            options.tls.verifyMode  = TlsVerifyMode::InsecureNoVerify;

            static HttpsClientTransport transport;
            transport.setOptions(options);
            SC_TEST_EXPECT(transport.init(client));

            char               bodyStorage[64];
            HttpsBodyCollector collector;
            collector.storage = bodyStorage;

            Result clientError(true);
            int    clientErrors = 0;

            client.onResponse = [&](HttpAsyncClientResponse& response)
            {
                SC_TEST_EXPECT(response.getParser().statusCode == 200);
                collector.attach(response);
            };
            client.onError = [&](Result result)
            {
                clientError = result;
                clientErrors++;
            };

            AsyncLoopTimeout timeout;
            timeout.callback = [](AsyncLoopTimeout::Result&)
            { SC_TESTING_ASSERT_RELEASE("HttpsTest client request timed out" and false); };
            SC_TEST_EXPECT(timeout.start(loop, TimeMs{2000}));
            loop.excludeFromActiveCount(timeout);

            String url = StringEncoding::Ascii;
            SC_TEST_EXPECT(StringBuilder::format(url, "https://127.0.0.1:{}/", tcpPort));
            SC_TEST_EXPECT(client.get(loop, url.view()));
            SC_TEST_EXPECT(loop.run());

            SC_TEST_EXPECT(collector.valid);
            SC_TEST_EXPECT(collector.ended == (not truncate));
            SC_TEST_EXPECT(bytesEqual(collector.view(), {"SOCKET", 6}));
            if (truncate)
            {
                SC_TEST_EXPECT(clientErrors == 1);
                SC_TEST_EXPECT(resultEquals(
                    clientError,
                    SC::Result::Error(SC::TlsResultCategory,
                                      SC::TlsError::AsyncDecryptStreamEncryptedStreamEndedWithoutCloseNotify)));
            }
            else
            {
                SC_TEST_EXPECT(clientErrors == 0);
            }
            SC_TEST_EXPECT(not transport.isActive());

            SC_TEST_EXPECT(client.close());
            SC_TEST_EXPECT(transport.close());
            SC_TEST_EXPECT(peerThread.join());
            SC_TEST_EXPECT(params.result);
            SC_TEST_EXPECT(params.server.close());
            SC_TEST_EXPECT(loop.close());
        }
    }

#if SC_PLATFORM_WINDOWS || SC_PLATFORM_APPLE
    void testExternalNativeEof()
    {
        if (not test_section("native client external peer verifies EOF", Execute::OnlyExplicit))
            return;
        ProcessEnvironment environment;
        StringSpan         host;
        SC_TEST_EXPECT(environment.get("SC_HTTPS_EOF_HOST", host));
        SC_TEST_EXPECT(not host.isEmpty());
        StringSpan mode;
        SC_TEST_EXPECT(environment.get("SC_HTTPS_EOF_MODE", mode));
        SC_TEST_EXPECT(mode == "abrupt" or mode == "graceful" or mode == "notified-truncated");
        const bool     graceful = mode == "graceful";
        AsyncEventLoop loop;
        SC_TEST_EXPECT(createHttpsTestEventLoop(loop));
        static HttpAsyncClientConnection<4, 6, 8 * 1024, 8 * 1024> storage;
        HttpAsyncClient                                            client;
        SC_TEST_EXPECT(client.init(storage));
        HttpsClientOptions options;
#if SC_PLATFORM_WINDOWS
        options.backend.backend = TlsBackendKind::Schannel;
#else
        options.backend.backend = TlsBackendKind::SecureTransport;
#endif
        options.tls.minimumVersion = TlsVersion::TLS12;
        options.tls.maximumVersion = TlsVersion::TLS12;
        // This controlled fixture tests EOF lifecycle, not certificate trust.
        options.tls.verifyMode = TlsVerifyMode::InsecureNoVerify;
        HttpsClientTransport transport;
        transport.setOptions(options);
        SC_TEST_EXPECT(transport.init(client));
        char               body[64];
        HttpsBodyCollector collector;
        collector.storage = body;
        struct Context
        {
            HttpsClientTransport& transport;
            HttpsBodyCollector&   collector;

            TlsBackendKind backend;

            int errors = 0;

            Result failure = Result(true);

            bool nativeResponse = false;
            bool statusOk       = false;
        } context         = {transport, collector, options.backend.backend};
        client.onResponse = [&context](HttpAsyncClientResponse& response)
        {
            context.statusOk       = response.getParser().statusCode == 200;
            const auto& info       = HttpsTestHooks::connection(context.transport).getInfo();
            context.nativeResponse = info.backend == context.backend and info.negotiatedVersion == TlsVersion::TLS12;
            context.collector.attach(response);
        };
        client.onError = [&context](Result result)
        {
            ++context.errors;
            context.failure = result;
        };
        AsyncLoopTimeout timeout;
        timeout.callback = [](AsyncLoopTimeout::Result&)
        { SC_TESTING_ASSERT_RELEASE("Native external EOF client timed out" and false); };
        SC_TEST_EXPECT(timeout.start(loop, TimeMs{2000}));
        loop.excludeFromActiveCount(timeout);
        String url = StringEncoding::Ascii;
        SC_TEST_EXPECT(StringBuilder::format(url, "https://{}:{}/", host, report.mapPort(9060)));
        SC_TEST_EXPECT(client.get(loop, url.view()));
        SC_TEST_EXPECT(loop.run());
        SC_TEST_EXPECT(context.nativeResponse and context.statusOk);
        SC_TEST_EXPECT(collector.valid);
        SC_TEST_EXPECT(bytesEqual(collector.view(), {"SOCKET", 6}));
        if (graceful)
        {
            SC_TEST_EXPECT(collector.ended);
            SC_TEST_EXPECT(context.errors == 0);
        }
        else
        {
            SC_TEST_EXPECT(not collector.ended);
            SC_TEST_EXPECT(context.errors == 1);
            if (mode == "abrupt")
            {
                SC_TEST_EXPECT(context.failure.isError(
                    TlsResultCategory, TlsError::AsyncDecryptStreamEncryptedStreamEndedWithoutCloseNotify));
            }
            else
            {
                SC_TEST_EXPECT(context.failure.isError(HttpResultCategory, HttpError::ClientResponseIncomplete));
            }
        }
        SC_TEST_EXPECT(not transport.isActive());
        SC_TEST_EXPECT(client.close());
        SC_TEST_EXPECT(transport.close());
        SC_TEST_EXPECT(loop.close());
    }
#endif

    void testHandshakeEofCleanup()
    {
        if (test_section("handshake EOF reports one error and releases TLS state"))
            checkHandshakeFailure(false);
    }

    void testClientHandshakeTimeout()
    {
        if (test_section("TLS handshake timeout reports transport error"))
            checkHandshakeFailure(true);
    }

    void checkHandshakeFailure(bool stall)
    {
        TlsBackendOptions probeOptions;
        probeOptions.backend = httpsLifecycleTestBackend();

        TlsBackend probe;
        Result     probeResult = probe.init(probeOptions);
#if SC_PLATFORM_WINDOWS || SC_PLATFORM_APPLE
        SC_TEST_EXPECT(probeResult);
#endif
        if (probeResult)
        {
            SC_TEST_EXPECT(probe.getKind() == probeOptions.backend);
            SC_TEST_EXPECT(probe.close());

            const uint16_t        tcpPort = report.mapPort(stall ? 9065 : 9057);
            HttpsPeerThreadParams params;
            SC_TEST_EXPECT(params.listen(tcpPort));

            Thread peerThread;
            auto   peerThreadFunction = [&params, stall](Thread& thread)
            {
                thread.setThreadName(SC_NATIVE_STR("HttpsHandshakePeer"));
                params.result = stall ? acceptHoldAndClose(params.server, params.family, 250)
                                      : acceptAndClose(params.server, params.family);
            };
            SC_TEST_EXPECT(peerThread.start(peerThreadFunction));

            AsyncEventLoop loop;
            SC_TEST_EXPECT(createHttpsTestEventLoop(loop));

            static HttpAsyncClientConnection<4, 6, 8 * 1024, 8 * 1024> clientStorage;

            HttpAsyncClient client;
            SC_TEST_EXPECT(client.init(clientStorage));

            HttpsClientOptions options;
            options.backend.backend = probeOptions.backend;
            options.tls.verifyMode  = TlsVerifyMode::InsecureNoVerify;
            if (stall)
                options.handshakeTimeout = TimeMs{20};

            static HttpsClientTransport transport;
            transport.setOptions(options);
            SC_TEST_EXPECT(transport.init(client));

            int responses     = 0;
            client.onResponse = [&](HttpAsyncClientResponse&) { ++responses; };

            int    errors        = 0;
            Result observedError = Result(true);
            client.onError       = [&](Result result)
            {
                errors++;
                observedError = result;
            };

            AsyncLoopTimeout timeout;
            timeout.callback = [](AsyncLoopTimeout::Result&)
            { SC_TESTING_ASSERT_RELEASE("HttpsTest TLS handshake timeout stalled" and false); };
            SC_TEST_EXPECT(timeout.start(loop, TimeMs{2000}));
            loop.excludeFromActiveCount(timeout);

            String url = StringEncoding::Ascii;
            SC_TEST_EXPECT(StringBuilder::format(url, "https://127.0.0.1:{}/", tcpPort));
            SC_TEST_EXPECT(client.get(loop, url.view()));
            SC_TEST_EXPECT(loop.run());

            SC_TEST_EXPECT(errors == 1);
            SC_TEST_EXPECT(responses == 0);
            if (stall)
            {
                SC_TEST_EXPECT(resultEquals(
                    observedError,
                    SC::Result::Error(SC::HttpsResultCategory, SC::HttpsError::ClientTransportTLSHandshakeTimedOut)));
            }
            else
            {
                SC_TEST_EXPECT(observedError.isError(TlsResultCategory,
                                                     TlsError::AsyncHandshakePumpEncryptedStreamEndedDuringHandshake));
            }
            SC_TEST_EXPECT(not transport.isActive());

            SC_TEST_EXPECT(client.close());
            SC_TEST_EXPECT(loop.run());
            SC_TEST_EXPECT(clientStorage.readableSocketStream.request.isFree());
            SC_TEST_EXPECT(clientStorage.writableSocketStream.request.isFree());
            SC_TEST_EXPECT(errors == 1);
            SC_TEST_EXPECT(responses == 0);
            SC_TEST_EXPECT(transport.close());
            SC_TEST_EXPECT(peerThread.join());
            SC_TEST_EXPECT(params.result);
            SC_TEST_EXPECT(params.server.close());
            SC_TEST_EXPECT(loop.close());
        }
        else
        {
            SC_TEST_EXPECT(not probe.isInitialized());
        }
    }

    void testHandshakeTimerCancellation()
    {
        if (test_section("timer cancellation during handshake releases callbacks"))
        {
            TlsBackendOptions probeOptions;
            probeOptions.backend = httpsLifecycleTestBackend();

            TlsBackend probe;
            Result     probeResult = probe.init(probeOptions);
#if SC_PLATFORM_WINDOWS || SC_PLATFORM_APPLE
            SC_TEST_EXPECT(probeResult);
#endif
            if (probeResult)
            {
                SC_TEST_EXPECT(probe.getKind() == probeOptions.backend);
                SC_TEST_EXPECT(probe.close());

                const uint16_t        tcpPort = report.mapPort(9059);
                HttpsPeerThreadParams params;
                SC_TEST_EXPECT(params.listen(tcpPort));

                Thread peerThread;
                auto   peerThreadFunction = [&params](Thread& thread)
                {
                    thread.setThreadName(SC_NATIVE_STR("HttpsHandshakeCancelPeer"));
                    params.result = acceptHoldAndClose(params.server, params.family, 100);
                };
                SC_TEST_EXPECT(peerThread.start(peerThreadFunction));

                AsyncEventLoop loop;
                SC_TEST_EXPECT(createHttpsTestEventLoop(loop));

                static HttpAsyncClientConnection<4, 6, 8 * 1024, 8 * 1024> clientStorage;

                HttpAsyncClient client;
                SC_TEST_EXPECT(client.init(clientStorage));

                HttpsClientOptions options;
                options.backend.backend = probeOptions.backend;
                options.tls.verifyMode  = TlsVerifyMode::InsecureNoVerify;

                static HttpsClientTransport transport;
                transport.setOptions(options);
                SC_TEST_EXPECT(transport.init(client));

                int responses     = 0;
                client.onResponse = [&](HttpAsyncClientResponse&) { ++responses; };

                int errors     = 0;
                client.onError = [&](Result) { errors++; };

                AsyncLoopTimeout cancellationTimer;
                struct Context
                {
                    HttpsTest*            test              = nullptr;
                    HttpAsyncClient*      client            = nullptr;
                    HttpsClientTransport* transport         = nullptr;
                    AsyncEventLoop*       loop              = nullptr;
                    AsyncLoopTimeout*     cancellationTimer = nullptr;
                    bool                  cancelled         = false;
                    bool                  sawActiveTls      = false;

                    void poll(AsyncLoopTimeout::Result&)
                    {
                        if (transport->isActive())
                        {
                            sawActiveTls = true;
                            test->recordExpectation("cancel a handshaking TLS connection",
                                                    HttpsTestHooks::connection(*transport).getState() ==
                                                        TlsConnectionState::Handshaking);
                            cancelled = test->recordExpectation("close HTTPS client during handshake", client->close());
                            test->recordExpectation(
                                "retain HTTPS claim until socket cancellation completes",
                                transport->close().isError(HttpResultCategory,
                                                           HttpError::TransportMutationRequiresQuiescence));
                            return;
                        }
                        test->recordExpectation("reschedule HTTPS cancellation poll",
                                                cancellationTimer->start(*loop, TimeMs{1}));
                    }
                } context;

                context.test              = this;
                context.client            = &client;
                context.transport         = &transport;
                context.loop              = &loop;
                context.cancellationTimer = &cancellationTimer;
                cancellationTimer.callback.bind<Context, &Context::poll>(context);
                SC_TEST_EXPECT(cancellationTimer.start(loop, TimeMs{1}));

                AsyncLoopTimeout timeout;
                timeout.callback = [](AsyncLoopTimeout::Result&)
                { SC_TESTING_ASSERT_RELEASE("HttpsTest handshake cancellation timed out" and false); };
                SC_TEST_EXPECT(timeout.start(loop, TimeMs{2000}));
                loop.excludeFromActiveCount(timeout);

                String url = StringEncoding::Ascii;
                SC_TEST_EXPECT(StringBuilder::format(url, "https://127.0.0.1:{}/", tcpPort));
                SC_TEST_EXPECT(client.get(loop, url.view()));
                SC_TEST_EXPECT(loop.run());

                SC_TEST_EXPECT(context.sawActiveTls);
                SC_TEST_EXPECT(context.cancelled);
                SC_TEST_EXPECT(errors == 0);
                SC_TEST_EXPECT(responses == 0);
                SC_TEST_EXPECT(not transport.isActive());

                SC_TEST_EXPECT(transport.close());
                SC_TEST_EXPECT(peerThread.join());
                SC_TEST_EXPECT(params.result);
                SC_TEST_EXPECT(params.server.close());
                SC_TEST_EXPECT(loop.close());
            }
            else
            {
                SC_TEST_EXPECT(not probe.isInitialized());
            }
        }
    }

    void testServerStorageAndBackendPolicy()
    {
        if (test_section("portable HTTPS provider selection"))
        {
            using Server      = HttpsServer<4>;
            const auto native = Server::forNegotiation();
            SC_TEST_EXPECT(native.backend.backend == HttpsClient::forVersion(TlsVersion::TLS13).backend);
            const auto            provider = TlsBackendKind::OpenSSL3;
            const Server::Options mixed    = Server::forNegotiation(provider);
            SC_TEST_EXPECT(mixed.backend.backend == provider);
            SC_TEST_EXPECT(mixed.backend.minimumVersion == TlsVersion::TLS12);
            SC_TEST_EXPECT(mixed.tls.minimumVersion == TlsVersion::TLS12);
            SC_TEST_EXPECT(mixed.tls.maximumVersion == TlsVersion::TLS13);
            const auto pinned = Server::forVersion(TlsVersion::TLS13, provider);
            SC_TEST_EXPECT(pinned.backend.backend == provider);
            SC_TEST_EXPECT(pinned.tls.minimumVersion == pinned.tls.maximumVersion);
            const auto client = HttpsClient::forVersion(TlsVersion::TLS13, provider);
            SC_TEST_EXPECT(client.backend == provider);
            SC_TEST_EXPECT(client.tls.verifyMode == TlsVerifyMode::VerifyPeer);
            SC_TEST_EXPECT(Server::forVersion(TlsVersion::Unknown, provider).backend.backend == TlsBackendKind::None);
            const auto existing = TlsProvisionOptions::existingKey("App.v1");
            SC_TEST_EXPECT(existing.persistence == TlsPersistence::ExistingOnly);
            SC_TEST_EXPECT(existing.name == "App.v1");
        }

        if (test_section("server storage and backend policy"))
        {
            using ServerConnection = HttpAsyncConnection<2, 2, 1024, 1024>;
            static ServerConnection serverConnections[2];

            static HttpAsyncServer server;
            SC_TEST_EXPECT(server.init(Span<ServerConnection>(serverConnections)));

            static HttpsServerConnection insufficientTlsConnections[1];

            static HttpsServerTransport transport;
            SC_TEST_EXPECT(resultEquals(
                transport.init(server, Span<HttpsServerConnection>(insufficientTlsConnections)),
                SC::Result::Error(SC::HttpsResultCategory,
                                  SC::HttpsError::ServerTransportConnectionStorageDoesNotMatchHTTPServerStorage)));

            static HttpsServerConnection tlsConnections[2];

            HttpsServerOptions options;
#if SC_PLATFORM_WINDOWS
            options.backend.backend = TlsBackendKind::Schannel;
#else
            options.backend.backend = TlsBackendKind::SecureTransport;
#endif
#if SC_PLATFORM_WINDOWS || SC_PLATFORM_APPLE
            char identity[4096];
            SC_TEST_EXPECT(setDefaultNativeTestIdentity(options, identity));
#endif
            transport.setOptions(options);
#if SC_PLATFORM_WINDOWS || SC_PLATFORM_APPLE
            bool available = false;
            SC_TEST_EXPECT(expectNativeTlsServerAvailability(available));
            if (not available)
            {
                SC_TEST_EXPECT(resultEquals(
                    transport.init(server, Span<HttpsServerConnection>(tlsConnections)),
                    Result::Error(TlsResultCategory, TlsError::BackendSecureTransportMemoryPKCS12ImportUnavailable)));
            }
            else
            {
                SC_TEST_EXPECT(transport.init(server, Span<HttpsServerConnection>(tlsConnections)));
                HttpsServerTransport competing;
                competing.setOptions(options);
                SC_TEST_EXPECT(competing.init(server, tlsConnections)
                                   .isError(HttpResultCategory, HttpError::TransportAlreadyClaimed));
                SC_TEST_EXPECT(competing.close());
                SC_TEST_EXPECT(competing.init(server, tlsConnections)
                                   .isError(HttpResultCategory, HttpError::TransportAlreadyClaimed));
                SC_TEST_EXPECT(resultEquals(
                    transport.init(server, Span<HttpsServerConnection>(tlsConnections)),
                    SC::Result::Error(SC::HttpsResultCategory, SC::HttpsError::ServerTransportAlreadyAttached)));
                SC_TEST_EXPECT(transport.close());
                SC_TEST_EXPECT(competing.init(server, tlsConnections));
                SC_TEST_EXPECT(transport.close());
                SC_TEST_EXPECT(transport.init(server, tlsConnections)
                                   .isError(HttpResultCategory, HttpError::TransportAlreadyClaimed));
                SC_TEST_EXPECT(competing.close());
                SC_TEST_EXPECT(transport.init(server, tlsConnections));
            }
#else
            SC_TEST_EXPECT(resultEquals(
                transport.init(server, Span<HttpsServerConnection>(tlsConnections)),
                SC::Result::Error(SC::TlsResultCategory, SC::TlsError::BackendRequestedBackendCannotSatisfyOptions)));
#endif
            SC_TEST_EXPECT(transport.close());

#if SC_PLATFORM_WINDOWS || SC_PLATFORM_APPLE
            if (available)
            {
                auto nativeFailure = [](TlsError schannel, TlsError apple)
                {
#if SC_PLATFORM_WINDOWS
                    (void)apple;
                    return Result::Error(TlsResultCategory, schannel);
#else
                    (void)schannel;
                    return Result::Error(TlsResultCategory, apple);
#endif
                };
                {
                    StringSpan protocols[]    = {"h2"};
                    options.tls.alpnProtocols = protocols;
                    transport.setOptions(options);
                    SC_TEST_EXPECT(resultEquals(
                        transport.init(server, tlsConnections),
                        SC::Result::Error(SC::HttpsResultCategory, SC::HttpsError::ServerTransportSupportsHttp11ALPN)));
                    options.tls.alpnProtocols = {};
                }
                {
                    options.tls.maximumVersion = TlsVersion::TLS13;
                    transport.setOptions(options);
#if SC_PLATFORM_WINDOWS
                    TlsBackend probe;
                    SC_TEST_EXPECT(probe.init());
                    const bool mixed = probe.getCapabilities().supportsTLS13;
                    SC_TEST_EXPECT(probe.close());
                    if (mixed)
                    {
                        SC_TEST_EXPECT(transport.init(server, tlsConnections));
                        SC_TEST_EXPECT(transport.close());
                    }
                    else
#endif
                    {
                        SC_TEST_EXPECT(resultEquals(
                            transport.init(server, tlsConnections),
                            nativeFailure(TlsError::ConnectionSchannelMaximumTLSVersionNotSupported,
                                          TlsError::ConnectionSecureTransportMaximumTLSVersionNotSupported)));
                    }
                    options.tls.maximumVersion = TlsVersion::Unknown;
                }
                {
                    options.tls.verifyMode = TlsVerifyMode::VerifyPeer;
                    transport.setOptions(options);
                    SC_TEST_EXPECT(resultEquals(
                        transport.init(server, tlsConnections),
                        nativeFailure(
                            TlsError::ConnectionSchannelClientCertificateVerificationNotImplementedYet,
                            TlsError::ConnectionSecureTransportClientCertificateVerificationNotImplementedYet)));
                    options.tls.verifyMode = TlsVerifyMode::Default;
                }
                {
                    TlsServerNameCertificate namedCertificate;
                    namedCertificate.serverName        = "api.localhost";
                    options.tls.serverNameCertificates = {&namedCertificate, 1};
                    transport.setOptions(options);
                    SC_TEST_EXPECT(resultEquals(
                        transport.init(server, tlsConnections),
                        nativeFailure(TlsError::ConnectionSchannelSNICertificateSelectionNotImplementedYet,
                                      TlsError::ConnectionSecureTransportSNICertificateSelectionNotImplementedYet)));
                    options.tls.serverNameCertificates = {};
                }
            }
#endif

            static AsyncEventLoop loop;
            SC_TEST_EXPECT(createHttpsTestEventLoop(loop));
            SC_TEST_EXPECT(server.startExternal(loop));
            transport.setOptions(options);
            SC_TEST_EXPECT(
                resultEquals(transport.init(server, Span<HttpsServerConnection>(tlsConnections)),
                             SC::Result::Error(SC::HttpsResultCategory,
                                               SC::HttpsError::ServerTransportInitRequiresStoppedHTTPServer)));
            SC_TEST_EXPECT(server.stop());
            SC_TEST_EXPECT(server.close());
            SC_TEST_EXPECT(loop.close());
        }
    }

#if SC_PLATFORM_WINDOWS
    void testSchannelMalformedTls()
    {
        if (test_section("Schannel rejects malformed TLS before HTTP"))
        {
            const uint16_t        tcpPort = report.mapPort(9090);
            HttpsPeerThreadParams params;
            SC_TEST_EXPECT(params.listen(tcpPort));

            Thread peerThread;
            auto   peerThreadFunction = [params = &params](Thread& thread)
            {
                thread.setThreadName(SC_NATIVE_STR("HttpsMalformedTlsPeer"));
                params->result = acceptAndSendMalformedTls(params->server, params->family);
            };
            SC_TEST_EXPECT(peerThread.start(peerThreadFunction));

            AsyncEventLoop loop;
            SC_TEST_EXPECT(createHttpsTestEventLoop(loop));

            static HttpAsyncClientConnection<4, 6, 8 * 1024, 8 * 1024> clientStorage;

            HttpAsyncClient client;
            SC_TEST_EXPECT(client.init(clientStorage));

            HttpsClientOptions options;
            options.backend.backend    = TlsBackendKind::Schannel;
            options.tls.verifyMode     = TlsVerifyMode::VerifyPeer;
            options.tls.maximumVersion = TlsVersion::TLS12;

            static HttpsClientTransport transport;
            transport.setOptions(options);
            SC_TEST_EXPECT(transport.init(client));

            int clientErrors  = 0;
            int responses     = 0;
            client.onResponse = [&](HttpAsyncClientResponse&) { responses++; };
            client.onError    = [&](Result result)
            {
                clientErrors++;
                SC_TEST_EXPECT(
                    resultEquals(result, SC::Result::Error(SC::TlsResultCategory,
                                                           SC::TlsError::ConnectionSchannelReceivedInvalidTLSMessage)));
            };

            AsyncLoopTimeout timeout;
            timeout.callback = [](AsyncLoopTimeout::Result&)
            { SC_TESTING_ASSERT_RELEASE("HttpsTest malformed Schannel peer timed out" and false); };
            SC_TEST_EXPECT(timeout.start(loop, TimeMs{3000}));
            loop.excludeFromActiveCount(timeout);

            String url = StringEncoding::Ascii;
            SC_TEST_EXPECT(StringBuilder::format(url, "https://localhost:{}/", tcpPort));
            SC_TEST_EXPECT(client.head(loop, url.view()));
            SC_TEST_EXPECT(loop.run());

            SC_TEST_EXPECT(clientErrors == 1);
            SC_TEST_EXPECT(responses == 0);
            SC_TEST_EXPECT(client.close());
            SC_TEST_EXPECT(transport.close());
            SC_TEST_EXPECT(peerThread.join());
            SC_TEST_EXPECT(params.result);
            SC_TEST_EXPECT(params.server.close());
            SC_TEST_EXPECT(loop.close());
        }
    }
#endif
};

namespace SC
{
void runHttpsTest(SC::TestReport& report) { HttpsTest test(report); }
} // namespace SC

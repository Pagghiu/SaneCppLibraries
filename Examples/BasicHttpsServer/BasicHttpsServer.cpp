// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#include "../../Libraries/File/File.h"
#include "../../Libraries/Http/HttpAsyncServer.h"
#include "../../Libraries/Https/Https.h"
#include "../../Libraries/Https/HttpsNetwork.h"
#include "../../Libraries/Process/Process.h"
#include "../../Libraries/Socket/Socket.h"
#include "../../Libraries/Strings/CommandLine.h"
#include "../../Libraries/Strings/Console.h"
#include "../../Libraries/Tls/TlsErrorFormatter.h"

namespace SC
{
static constexpr ResultCategory BasicHttpsServerResultCategory = ResultCategory(0x80000033u);

enum class BasicHttpsServerError : uint32_t
{
    InvalidArguments = 1,
    IdentityFileTooLarge,
    NegotiatedTlsInfoUnavailable,
};

struct BasicHttpsServerExample
{
    Console console;

    StringView address = "127.0.0.1";
    uint16_t   port    = 8443;
    int32_t    seconds = 30;

    StringView certificatePath;
    StringView keyPath;
    StringView keyName;
    StringView intermediatePath;
    StringView identityPath;
    StringView provider   = "auto";
    StringView tlsVersion = "1.2";

    using Connection = HttpAsyncConnection<4, 6, 8 * 1024, 8 * 1024>;
    Connection connections[4];

    HttpsServerConnection tlsConnections[4];

    AsyncEventLoop       loop;
    HttpAsyncServer      server;
    HttpsServerTransport https;
    AsyncLoopTimeout     lifetime;

#if SC_PLATFORM_APPLE && defined(__BLOCKS__)
    TlsNetworkRuntime            runtime;
    TlsNetworkIdentity           identity;
    TlsNetworkConnectionStorage  scratch[4];
    TlsNetworkConnection         slots[4];
    TlsNetworkConnection*        slotList[4] = {};
    TlsNetworkEvent              listenerEvents[16];
    TlsNetworkListener           listener;
    HttpsNetworkServerConnection mappings[4];
    HttpsNetworkServerTransport  network;

    size_t initializedSlots    = 0;
    bool   listenerInitialized = false;

    Result startNetwork(const TlsPkcs12Identity& source)
    {
        SC_TRY(runtime.init());
        SC_TRY(identity.init(runtime, source));
        for (size_t idx = 0; idx < 4; ++idx)
        {
            SC_TRY(scratch[idx].init(slots[idx], runtime, loop, connections[idx].buffersPool));
            ++initializedSlots;
            slotList[idx] = &slots[idx];
            mappings[idx].setStorage(connections[idx], slots[idx]);
        }
        SC_TRY(listener.init(runtime, loop, slotList, listenerEvents));
        listenerInitialized = true;
        HttpsNetworkServerOptions options;
        options.address            = address;
        options.tls.minimumVersion = TlsVersion::TLS13;
        options.tls.maximumVersion = TlsVersion::TLS13;
        network.setOptions(options);
        SC_TRY(network.init(server, listener, mappings));
        network.onReady = [this](uint16_t)
        {
            networkReady = true;
            announce();
        };
        network.onError = [this](Result result)
        {
            if (networkReady)
            {
                onPeerError(result);
                return;
            }
            stopResult = result;
            (void)lifetime.unschedule(loop);
            (void)network.stop();
        };
        return network.start(loop, port, identity);
    }

    bool networkReady = false;
#endif

    Result stopResult = Result(true);
    size_t requests   = 0;
    size_t peerErrors = 0;

    bool started = false;

#if SC_PLATFORM_WINDOWS
    char certificateMemory[16 * 1024];
    char intermediateMemory[16 * 1024];

    Span<const char> intermediates[1];
#elif SC_PLATFORM_APPLE
    char identityMemory[64 * 1024];
#else
    char certificateMemory[32 * 1024];
    char keyMemory[16 * 1024];
#endif

    Result readIdentityFile(StringSpan path, Span<char> storage, Span<const char>& contents)
    {
        FileDescriptor file;
        SC_TRY(file.open(path, FileOpen::Read));
        Span<char> bytes;
        SC_TRY(file.readUntilFullOrEOF(storage, bytes));
        char       overflow;
        Span<char> extra;
        SC_TRY(file.read({&overflow, 1}, extra));
        SC_TRY(extra.empty()
                   ? Result(true)
                   : Result::Error(BasicHttpsServerResultCategory, BasicHttpsServerError::IdentityFileTooLarge));
        SC_TRY(file.close());
        contents = bytes;
        return Result(true);
    }

    Result configurePolicy(HttpsServerOptions& options)
    {
        if (tlsVersion == "1.2")
        {
            options.tls.minimumVersion = TlsVersion::TLS12;
            options.tls.maximumVersion = TlsVersion::TLS12;
        }
        else if (tlsVersion == "1.3")
        {
            options.tls.minimumVersion     = TlsVersion::TLS13;
            options.tls.maximumVersion     = TlsVersion::TLS13;
            options.backend.minimumVersion = TlsVersion::TLS13;
        }
        else
            return Result::Error(BasicHttpsServerResultCategory, BasicHttpsServerError::InvalidArguments);
#if SC_PLATFORM_WINDOWS
        options.backend.backend = TlsBackendKind::Schannel;
#elif SC_PLATFORM_APPLE
#if defined(__BLOCKS__)
        if (tlsVersion == "1.3")
            return Result(true);
#endif
        options.backend.backend = TlsBackendKind::SecureTransport;
#else
        if (provider == "gnutls")
            options.backend.backend = TlsBackendKind::GnuTLS;
        else if (provider == "openssl")
            options.backend.backend = TlsBackendKind::OpenSSL3;
        else if (provider != "auto")
            return Result::Error(BasicHttpsServerResultCategory, BasicHttpsServerError::InvalidArguments);
#endif
        SC_TRY((tlsVersion != "1.3" or options.backend.backend == TlsBackendKind::Auto or
                TlsBackend::canSatisfy(options.backend.backend, options.backend))
                   ? Result(true)
                   : Result::Error(TlsResultCategory, TlsError::BackendMinimumTLSVersionNotSupported));
        return Result(true);
    }

    Result configureIdentity(HttpsServerOptions& options, ProcessEnvironment& environment)
    {
#if SC_PLATFORM_WINDOWS
        (void)environment;
        SC_TRY(not certificatePath.isEmpty() and not keyName.isEmpty()
                   ? Result(true)
                   : Result::Error(BasicHttpsServerResultCategory, BasicHttpsServerError::InvalidArguments));
        SC_TRY(readIdentityFile(certificatePath, certificateMemory,
                                options.tls.schannelBorrowedIdentity.leafCertificateDer));
        options.tls.schannelBorrowedIdentity.keyName = keyName;
        if (not intermediatePath.isEmpty())
        {
            SC_TRY(readIdentityFile(intermediatePath, intermediateMemory, intermediates[0]));
            options.tls.schannelBorrowedIdentity.intermediateCertificatesDer = intermediates;
        }
#elif SC_PLATFORM_APPLE
        SC_TRY(not identityPath.isEmpty()
                   ? Result(true)
                   : Result::Error(BasicHttpsServerResultCategory, BasicHttpsServerError::InvalidArguments));
        SC_TRY(readIdentityFile(identityPath, identityMemory, options.tls.pkcs12Identity.data));
        StringSpan password;
        if (environment.get("SC_HTTPS_IDENTITY_PASSWORD", password))
            options.tls.pkcs12Identity.password = password;
#else
        (void)environment;
        SC_TRY(not certificatePath.isEmpty() and not keyPath.isEmpty()
                   ? Result(true)
                   : Result::Error(BasicHttpsServerResultCategory, BasicHttpsServerError::InvalidArguments));
        SC_TRY(readIdentityFile(certificatePath, certificateMemory, options.tls.certificate.pemCertificateChain));
        SC_TRY(readIdentityFile(keyPath, keyMemory, options.tls.certificate.pemPrivateKey));
#endif
        return Result(true);
    }

    void onRequest(HttpConnection& connection)
    {
        const auto* info = https.getTlsInfo(connection);
#if SC_PLATFORM_APPLE && defined(__BLOCKS__)
        if (network.isActive())
            info = network.getTlsInfo(connection);
#endif
        if (info == nullptr)
        {
            onPeerError(
                Result::Error(BasicHttpsServerResultCategory, BasicHttpsServerError::NegotiatedTlsInfoUnavailable));
            return;
        }
        const StringSpan cipher = info->cipherName.isEmpty() ? StringSpan("unavailable") : info->cipherName;
        console.print("TLS: {} / {} / {}\n", info->backendName, info->negotiatedProtocol, cipher);
        ++requests;
        const Result sent = connection.response.sendText(200, "Hello over HTTPS\n");
        if (not sent)
            onPeerError(sent);
    }

    void onPeerError(Result error)
    {
        ++peerErrors;
        char message[256];
        if (formatTlsError(error, message))
            console.printError("Peer TLS error: {}\n", StringSpan::fromNullTerminated(message, StringEncoding::Ascii));
        console.printError("Peer error: category {} code {}\n", error.category().value, error.errorValue());
    }

    void onLifetime(AsyncLoopTimeout::Result&)
    {
#if SC_PLATFORM_APPLE && defined(__BLOCKS__)
        if (network.isActive())
        {
            stopResult = network.stop();
            return;
        }
#endif
        stopResult = server.stop();
    }

    void announce()
    {
        console.print("Listening: https://{}:{} ({} seconds, 4 connection slots)\n", address, port, seconds);
        console.flush();
    }

    Result runSession(const HttpsServerOptions& options)
    {
        AsyncEventLoop::Options loopOptions;
#if SC_PLATFORM_LINUX
        loopOptions.apiType = AsyncEventLoop::Options::ApiType::ForceUseEpoll;
#endif
        SC_TRY(loop.create(loopOptions));
        SC_TRY(server.init(Span<Connection>(connections)));
        server.onRequest.bind<BasicHttpsServerExample, &BasicHttpsServerExample::onRequest>(*this);
        server.onError.bind<BasicHttpsServerExample, &BasicHttpsServerExample::onPeerError>(*this);
        lifetime.callback.bind<BasicHttpsServerExample, &BasicHttpsServerExample::onLifetime>(*this);
#if SC_PLATFORM_APPLE && defined(__BLOCKS__)
        if (tlsVersion == "1.3")
        {
            SC_TRY(startNetwork(options.tls.pkcs12Identity));
        }
        else
#endif
        {
            https.setOptions(options);
            SC_TRY(https.init(server, tlsConnections));
            SC_TRY(server.start(loop, address, port));
            announce();
        }
        started = true;
        SC_TRY(lifetime.start(loop, TimeMs{seconds * 1000}));
        SC_TRY(loop.run());
        return stopResult;
    }

    Result run()
    {
        SC_TRY(port != 0 and seconds > 0 and seconds <= 3600
                   ? Result(true)
                   : Result::Error(BasicHttpsServerResultCategory, BasicHttpsServerError::InvalidArguments));
        ProcessEnvironment environment;
        HttpsServerOptions options;
        Result             result = configurePolicy(options);
        if (result)
            result = configureIdentity(options, environment);
        if (result)
            result = runSession(options);
        const auto remember = [&](Result cleanup)
        {
            if (result and not cleanup)
                result = cleanup;
        };
        if (loop.isInitialized())
        {
            remember(lifetime.unschedule(loop));
#if SC_PLATFORM_APPLE && defined(__BLOCKS__)
            if (network.isActive())
                remember(network.stop());
#endif
            if (server.isStarted())
                remember(server.stop());
            if (started)
                remember(server.close());
            remember(loop.run());
        }
        remember(https.close());
#if SC_PLATFORM_APPLE && defined(__BLOCKS__)
        if (listenerInitialized)
        {
            remember(listener.close());
            remember(network.close());
            remember(listener.shutdown());
        }
        for (size_t idx = 0; idx < initializedSlots; ++idx)
            remember(slots[idx].shutdown());
        if (identity.isInitialized())
            remember(identity.close());
        if (runtime.isInitialized())
            remember(runtime.close());
#endif
        if (loop.isInitialized())
            remember(loop.close());
        if (started)
        {
            console.print("Stopped: {} requests, {} peer errors\n", requests, peerErrors);
            console.flush();
        }
        return result;
    }

    Result start(Span<const StringSpan> arguments)
    {
        CommandLineOption options[7];
        size_t            count        = 0;
        const auto        stringOption = [&](StringView name, StringView help, StringView valueName, StringView& value)
        {
            auto& option     = options[count++];
            option.longName  = name;
            option.help      = help;
            option.valueName = valueName;
            option.value     = CommandLineValue::stringView(value);
        };
        stringOption("interface", "Listening address (default 127.0.0.1)", "ADDRESS", address);
        stringOption("tls-version", "Require exactly 1.2 (default) or 1.3; unsupported native policy fails", "VERSION",
                     tlsVersion);
        auto& portOption         = options[count++];
        portOption.longName      = "port";
        portOption.help          = "Listening port (default 8443)";
        portOption.valueName     = "PORT";
        portOption.value         = CommandLineValue::uint16(port);
        auto& durationOption     = options[count++];
        durationOption.longName  = "seconds";
        durationOption.help      = "Stop and drain after 1..3600 seconds (default 30)";
        durationOption.valueName = "SECONDS";
        durationOption.value     = CommandLineValue::int32(seconds);
#if SC_PLATFORM_WINDOWS
        stringOption("certificate", "Leaf certificate in DER format", "FILE", certificatePath);
        stringOption("intermediate", "Optional intermediate certificate in DER format", "FILE", intermediatePath);
        stringOption("key-name", "Existing CurrentUser Microsoft Software KSP RSA key name", "NAME", keyName);
#elif SC_PLATFORM_APPLE
        stringOption("identity", "PKCS#12 file; password in SC_HTTPS_IDENTITY_PASSWORD", "FILE", identityPath);
#else
        stringOption("certificate", "PEM certificate chain", "FILE", certificatePath);
        stringOption("private-key", "Unencrypted PEM private key", "FILE", keyPath);
        stringOption("backend", "auto, gnutls or openssl (default auto)", "PROVIDER", provider);
#endif
        CommandLineSpec spec;
        spec.programName  = "BasicHttpsServer";
        spec.summary      = "A fixed-storage HTTP/1.1 HTTPS server using OS/runtime TLS providers.";
        spec.options      = {options, count};
        const auto parsed = spec.parse(arguments);
        if (parsed.status == CommandLineParseResult::Status::HelpRequested)
        {
            StringFormatOutput output(StringEncoding::Utf8, console, true);
            SC_TRY(spec.writeHelp(output));
            console.flush();
            return Result(true);
        }
        if (parsed.status == CommandLineParseResult::Status::Error)
        {
            StringFormatOutput output(StringEncoding::Utf8, console, false);
            SC_TRY(spec.writeError(parsed, output));
            console.flushStdErr();
            return Result::Error(BasicHttpsServerResultCategory, BasicHttpsServerError::InvalidArguments);
        }
        return run();
    }
};
} // namespace SC

template <typename Char>
static int basicHttpsServerMain(int argc, Char** argv)
{
    using namespace SC;
    Console::tryAttachingToParentConsole();
    SocketNetworking::initNetworking();
    StringSpan           storage[20];
    CommandLineArguments arguments;
    if (not arguments.setFromMainArguments(argc, argv, storage))
        return 1;
    static BasicHttpsServerExample example;
    const Result                   result = example.start(arguments.values);
    if (not result)
    {
        if (result.isError(TlsResultCategory, TlsError::BackendMinimumTLSVersionNotSupported))
            example.console.printError("Requested TLS version is unavailable for the selected provider.\n");
        example.console.printError("Server failed: category {} code {}. Use --help for identity options.\n",
                                   result.category().value, result.errorValue());
        example.console.flushStdErr();
    }
    return result ? 0 : 1;
}

#if SC_PLATFORM_WINDOWS
int wmain(int argc, wchar_t** argv) { return basicHttpsServerMain(argc, argv); }
#else
int main(int argc, char** argv) { return basicHttpsServerMain(argc, argv); }
#endif

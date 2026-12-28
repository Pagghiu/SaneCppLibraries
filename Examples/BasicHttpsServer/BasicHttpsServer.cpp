// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#include "../../Libraries/File/File.h"
#include "../../Libraries/Http/HttpAsyncServer.h"
#include "../../Libraries/Https/HttpsServer.h"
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

    StringView address     = "127.0.0.1";
    uint16_t   port        = 8443;
    int32_t    seconds     = 30;
    int32_t    handshakeMs = 30000;

    StringView certificatePath;
    StringView keyPath;
    StringView keyName;
    StringView intermediatePath;
    StringView identityPath;
    StringView identityName;
    bool       allowPersistence = false;
    bool       existingOnly     = false;

    StringView provider   = "auto";
    StringView tlsVersion = "1.2";

    using Connection                 = HttpAsyncConnection<4, 6, 8 * 1024, 8 * 1024>;
    static constexpr size_t Capacity = 4;

    Connection connections[Capacity];

    char                 identityMemory[64 * 1024];
    Span<const char>     intermediates[1];
    TlsServerCredentials credentials;

    AsyncEventLoop        loop;
    HttpsServer<Capacity> server;
    AsyncLoopTimeout      lifetime;

    Result stopResult = Result(true);
    size_t requests   = 0;
    size_t peerErrors = 0;

    bool started = false;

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
        if (handshakeMs <= 0)
            return Result::Error(BasicHttpsServerResultCategory, BasicHttpsServerError::InvalidArguments);
        auto backend = TlsBackendKind::Auto;
        if (provider == "gnutls")
            backend = TlsBackendKind::GnuTLS;
        else if (provider == "openssl")
            backend = TlsBackendKind::OpenSSL3;
        else if (provider != "auto")
            return Result::Error(BasicHttpsServerResultCategory, BasicHttpsServerError::InvalidArguments);

        if (tlsVersion == "1.2")
            options = server.forVersion(TlsVersion::TLS12, backend);
        else if (tlsVersion == "1.3")
            options = server.forVersion(TlsVersion::TLS13, backend);
        else if (tlsVersion == "1.2-1.3")
            options = server.forNegotiation(backend);
        else
            return Result::Error(BasicHttpsServerResultCategory, BasicHttpsServerError::InvalidArguments);
        options.handshakeTimeout = {handshakeMs};
        return Result(true);
    }

    Result configureIdentity(HttpsServerOptions& options, ProcessEnvironment& environment)
    {
        if ((allowPersistence and existingOnly) or
            ((allowPersistence or existingOnly or not identityName.isEmpty()) and keyPath.isEmpty()))
            return Result::Error(BasicHttpsServerResultCategory, BasicHttpsServerError::InvalidArguments);
        TlsServerIdentity identity;
        if (not identityPath.isEmpty())
        {
            if (not certificatePath.isEmpty() or not keyPath.isEmpty() or not keyName.isEmpty() or
                not intermediatePath.isEmpty())
                return Result::Error(BasicHttpsServerResultCategory, BasicHttpsServerError::InvalidArguments);
            SC_TRY(readIdentityFile(identityPath, identityMemory, identity.pkcs12));
            (void)environment.get("SC_HTTPS_IDENTITY_PASSWORD", identity.password);
        }
        else
        {
            if (certificatePath.isEmpty() or keyPath.isEmpty() == keyName.isEmpty() or
                (keyName.isEmpty() and not intermediatePath.isEmpty()))
                return Result::Error(BasicHttpsServerResultCategory, BasicHttpsServerError::InvalidArguments);
            SC_TRY(readIdentityFile(certificatePath, {identityMemory, 32 * 1024}, identity.certificate));
            Span<char> extra{identityMemory + 32 * 1024, 16 * 1024};
            if (not keyPath.isEmpty())
            {
                SC_TRY(readIdentityFile(keyPath, extra, identity.privateKey));
                TlsProvisionReport  outcome;
                TlsProvisionOptions provision;
                provision.report = &outcome;
                provision.name   = identityName;
                if (allowPersistence)
                    provision.persistence = TlsPersistence::AllowIfRequired;
                else if (existingOnly)
                    provision.persistence = TlsPersistence::ExistingOnly;
                const Result prepared =
                    options.setPemIdentity(credentials, identity.certificate, identity.privateKey, provision);
                if (not outcome.cleanup and not outcome.primary)
                    console.printError("Additional provisioning cleanup failure: category {} code {}.\n",
                                       outcome.cleanup.category().value, outcome.cleanup.errorValue());
                return prepared;
            }
            identity.keyName = keyName;
            if (not intermediatePath.isEmpty())
            {
                SC_TRY(readIdentityFile(intermediatePath, extra, intermediates[0]));
                identity.intermediates = intermediates;
            }
        }
        return options.tls.setIdentity(identity);
    }

    void onRequest(HttpConnection& connection)
    {
        const auto* info = server.getTlsInfo(connection);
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

    void onError(Result result)
    {
        if (announced)
        {
            onPeerError(result);
            return;
        }
        stopResult = result;
        (void)lifetime.unschedule(loop);
        if (server.isStarted())
            (void)server.stop();
    }

    bool announced = false;

    void onLifetime(AsyncLoopTimeout::Result&) { stopResult = server.stop(); }

    void announce()
    {
        announced = true;
        console.print("Storage bytes: HTTP slot {}, HTTPS slot {}, server {}, credentials {}\n", sizeof(Connection),
                      sizeof(HttpsServer<2>) - sizeof(HttpsServer<1>), sizeof(server), sizeof(credentials));
        console.print("Listening: https://{}:{} ({} seconds, {} connection slots)\n", address, port, seconds,
                      sizeof(connections) / sizeof(Connection));
        console.flush();
    }

    Result runSession(const HttpsServerOptions& options)
    {
        AsyncEventLoop::Options loopOptions;
#if SC_PLATFORM_LINUX
        loopOptions.apiType = AsyncEventLoop::Options::ApiType::ForceUseEpoll;
#endif
        SC_TRY(loop.create(loopOptions));
        server.onRequest.bind<BasicHttpsServerExample, &BasicHttpsServerExample::onRequest>(*this);
        server.onReady.bind<BasicHttpsServerExample, &BasicHttpsServerExample::announce>(*this);
        server.onError.bind<BasicHttpsServerExample, &BasicHttpsServerExample::onError>(*this);
        lifetime.callback.bind<BasicHttpsServerExample, &BasicHttpsServerExample::onLifetime>(*this);
        SC_TRY(server.start(loop, connections, address, port, options));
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
            if (server.isStarted())
                remember(server.stop());
            remember(loop.run());
            remember(server.close());
            remember(loop.close());
        }
        if (started)
        {
            console.print("Stopped: {} requests, {} peer errors\n", requests, peerErrors);
            console.flush();
        }
        return result;
    }

    Result start(Span<const StringSpan> arguments)
    {
        CommandLineOption options[14];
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
        stringOption("tls-version", "1.2 (default), 1.3 or negotiated 1.2-1.3", "VERSION", tlsVersion);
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
        auto& timeoutOption      = options[count++];
        timeoutOption.longName   = "handshake-ms";
        timeoutOption.help       = "Positive handshake timeout in milliseconds (default 30000)";
        timeoutOption.valueName  = "MILLISECONDS";
        timeoutOption.value      = CommandLineValue::int32(handshakeMs);
        stringOption("certificate", "PEM chain or DER leaf for a named key", "FILE", certificatePath);
        stringOption("intermediate", "Optional intermediate certificate in DER format", "FILE", intermediatePath);
        stringOption("key-name", "Existing CurrentUser Microsoft Software KSP RSA key name", "NAME", keyName);
        stringOption("identity", "PKCS#12 file; password in SC_HTTPS_IDENTITY_PASSWORD", "FILE", identityPath);
        stringOption("private-key", "Unencrypted PEM private key", "FILE", keyPath);
        stringOption("identity-name", "Application key name for a named PEM policy", "NAME", identityName);
        auto& allow       = options[count++];
        allow.longName    = "allow-persistence";
        allow.help        = "Allow persistence with --identity-name (currently only reuses existing keys)";
        allow.value       = CommandLineValue::boolean(allowPersistence);
        auto& existing    = options[count++];
        existing.longName = "existing-only";
        existing.help     = "Require matching reuse where persistence is needed (requires --identity-name)";
        existing.value    = CommandLineValue::boolean(existingOnly);
        stringOption("backend", "auto, gnutls or openssl (default auto)", "PROVIDER", provider);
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
        char message[256];
        if (formatTlsError(result, message))
            example.console.printError("Server TLS error: {}\n",
                                       StringSpan::fromNullTerminated(message, StringEncoding::Ascii));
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

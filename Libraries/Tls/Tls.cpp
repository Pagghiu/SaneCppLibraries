// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#include "Tls.h"
#ifndef SC_TLS_ENABLE_TEST_HOOKS
#define SC_TLS_ENABLE_TEST_HOOKS 0
#endif

#include "../Common/Deferred.h"
#include "../Common/PlacementNew.h"
#include "Internal/TlsCheck.h"
#include "Internal/TlsTestHooks.h"
#if SC_PLATFORM_APPLE
#include "Internal/TlsApplePem.h"
#endif

#include <errno.h>
#include <string.h>

#if SC_PLATFORM_WINDOWS
#include "Internal/TlsClientHello.h"
#define SECURITY_WIN32 1
#include <Windows.h>
#include <bcrypt.h>
#include <ncrypt.h>
#include <winternl.h>
#ifndef SCHANNEL_USE_BLACKLISTS
#define SCHANNEL_USE_BLACKLISTS
#endif
#include <schannel.h>
#include <security.h>
#include <wincrypt.h>
#if defined(SC_TLS_ENABLE_MANAGED_PEM) && SC_TLS_ENABLE_MANAGED_PEM
#include <sddl.h>
#include <stdio.h>
#include <userenv.h>
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "userenv.lib")
#pragma comment(lib, "crypt32.lib")
#endif
#elif SC_PLATFORM_APPLE || SC_PLATFORM_LINUX
#include <dlfcn.h>
#endif

namespace SC
{
#if SC_PLATFORM_WINDOWS
#if defined(ISC_REQ_MESSAGES) and defined(ASC_REQ_MESSAGES) and defined(SECBUFFER_TRAFFIC_SECRETS) and                 \
    defined(BCRYPT_AES_GCM_ALG_HANDLE) and defined(SEC_I_CONTINUE_NEEDED_MESSAGE_OK)
#define SC_TLS_SCHANNEL_MESSAGES 1
#include "Internal/TlsSchannelKeys.inl"
#endif
enum class TlsSchannelCredentialRuntime : uint8_t
{
    Legacy,
    ModernTLS12,
    ModernTLS13,
};

static TlsSchannelCredentialRuntime schannelCredentialRuntime(uint32_t major, uint32_t build, bool serverOS)
{
    if (major > 10 or (major == 10 and build >= (serverOS ? 20348u : 22000u)))
        return TlsSchannelCredentialRuntime::ModernTLS13;
    if (major == 10 and build >= 17763)
        return TlsSchannelCredentialRuntime::ModernTLS12;
    return TlsSchannelCredentialRuntime::Legacy;
}

static Result schannelVersionPolicy(bool enableTLS13, TlsVersion minimum, TlsVersion maximum, bool server = false)
{
    const bool exactTLS13 = enableTLS13 and minimum == TlsVersion::TLS13 and
                            (maximum == TlsVersion::Unknown or maximum == TlsVersion::TLS13);
    SC_TRY(checkTls(minimum == TlsVersion::TLS12 or exactTLS13,
                    TlsError::ConnectionSchannelMinimumTLSVersionNotSupported));
    const bool mixedServer = server and enableTLS13 and minimum == TlsVersion::TLS12 and maximum == TlsVersion::TLS13;
    SC_TRY(checkTls(maximum == TlsVersion::Unknown or maximum == TlsVersion::TLS12 or exactTLS13 or mixedServer,
                    TlsError::ConnectionSchannelMaximumTLSVersionNotSupported));
    return Result(true);
}
#endif

struct TlsConnectionVTable;

struct TlsProviderRuntime
{
#if SC_PLATFORM_WINDOWS
    TlsSchannelCredentialRuntime schannelRuntime = TlsSchannelCredentialRuntime::Legacy;
#endif

    void* primaryLibrary   = nullptr;
    void* secondaryLibrary = nullptr;
    void* platformLibrary1 = nullptr;
    void* platformLibrary2 = nullptr;

    const TlsConnectionVTable* connectionVTable = nullptr;

#if SC_PLATFORM_WINDOWS
    void* pSchannelAcquireCredentials    = nullptr;
    void* pSchannelFreeCredentials       = nullptr;
    void* pSchannelInitializeContext     = nullptr;
    void* pSchannelAcceptContext         = nullptr;
    void* pSchannelDeleteContext         = nullptr;
    void* pSchannelQueryContext          = nullptr;
    void* pSchannelEncryptMessage        = nullptr;
    void* pSchannelDecryptMessage        = nullptr;
    void* pSchannelApplyControlToken     = nullptr;
    void* pSchannelCompleteAuthToken     = nullptr;
    void* pSchannelFreeCertificate       = nullptr;
    void* pSchannelCloseCertificateStore = nullptr;
    void* pSchannelFreeCNGObject         = nullptr;

#elif SC_PLATFORM_APPLE
    void* pSecureTransportCreateContext         = nullptr;
    void* pSecureTransportSetIOFuncs            = nullptr;
    void* pSecureTransportSetConnection         = nullptr;
    void* pSecureTransportSetPeerDomainName     = nullptr;
    void* pSecureTransportSetSessionOption      = nullptr;
    void* pSecureTransportSetProtocolVersionMin = nullptr;
    void* pSecureTransportSetProtocolVersionMax = nullptr;
    void* pSecureTransportCopyPeerTrust         = nullptr;
    void* pSecureTransportSetCertificate        = nullptr;

    void* pSecurityTrustSetAnchors     = nullptr;
    void* pSecurityTrustSetAnchorsOnly = nullptr;
    void* pSecurityTrustEvaluate       = nullptr;
    void* pCoreFoundationErrorGetCode  = nullptr;

    void* pSecureTransportHandshake  = nullptr;
    void* pSecureTransportRead       = nullptr;
    void* pSecureTransportWrite      = nullptr;
    void* pSecureTransportClose      = nullptr;
    void* pSecureTransportGetVersion = nullptr;

    void* pCoreFoundationDataCreate               = nullptr;
    void* pCoreFoundationStringCreate             = nullptr;
    void* pCoreFoundationDictionaryCreate         = nullptr;
    void* pCoreFoundationDictionaryGetValue       = nullptr;
    void* pCoreFoundationArrayCreateMutable       = nullptr;
    void* pCoreFoundationArrayAppendValue         = nullptr;
    void* pCoreFoundationArrayGetCount            = nullptr;
    void* pCoreFoundationArrayGetValue            = nullptr;
    void* pCoreFoundationRelease                  = nullptr;
    void* pCoreFoundationArrayCallbacks           = nullptr;
    void* pCoreFoundationDictionaryKeyCallbacks   = nullptr;
    void* pCoreFoundationDictionaryValueCallbacks = nullptr;

    const void* pCoreFoundationBooleanTrue = nullptr;

    void* pSecurityItemImport   = nullptr;
    void* pSecurityPkcs12Import = nullptr;

    const void* pSecurityImportPassphrase       = nullptr;
    const void* pSecurityImportToMemoryOnly     = nullptr;
    const void* pSecurityImportIdentity         = nullptr;
    const void* pSecurityImportCertificateChain = nullptr;
#endif

    void* pTLSClientMethod             = nullptr;
    void* pTLSServerMethod             = nullptr;
    void* pSSLCTXNew                   = nullptr;
    void* pSSLCTXFree                  = nullptr;
    void* pSSLCTXCtrl                  = nullptr;
    void* pSSLCTXSetVerify             = nullptr;
    void* pSSLCTXSetDefaultVerifyPaths = nullptr;
    void* pSSLCTXLoadVerifyLocations   = nullptr;
    void* pSSLCTXUseCertificate        = nullptr;
    void* pSSLCTXUsePrivateKey         = nullptr;
    void* pSSLCTXCheckPrivateKey       = nullptr;
    void* pSSLCTXGetCertStore          = nullptr;
    void* pX509StoreAddCert            = nullptr;
    void* pSSLCTXCallbackCtrl          = nullptr;
    void* pSSLCTXSetAlpnProtos         = nullptr;
    void* pSSLCTXSetAlpnSelectCB       = nullptr;
    void* pSSLNew                      = nullptr;
    void* pSSLFree                     = nullptr;
    void* pSSLSetSSLCTX                = nullptr;
    void* pSSLGetServername            = nullptr;
    void* pSSLSetBIO                   = nullptr;
    void* pSSLSetConnectState          = nullptr;
    void* pSSLSetAcceptState           = nullptr;
    void* pSSLDoHandshake              = nullptr;
    void* pSSLGetError                 = nullptr;
    void* pSSLRead                     = nullptr;
    void* pSSLWrite                    = nullptr;
    void* pSSLShutdown                 = nullptr;
    void* pSSLGetVersion               = nullptr;
    void* pSSLGet0AlpnSelected         = nullptr;
    void* pSSLGetCipherName            = nullptr;
    void* pSSLGetCurrentCipher         = nullptr;
    void* pSSLCipherGetName            = nullptr;
    void* pSSLSet1Host                 = nullptr;
    void* pSSLCtrl                     = nullptr;
    void* pBIOSMem                     = nullptr;
    void* pBIONew                      = nullptr;
    void* pBIORead                     = nullptr;
    void* pBIOWrite                    = nullptr;
    void* pBIOCtrl                     = nullptr;
    void* pBIOFree                     = nullptr;
    void* pBIONewMemBuf                = nullptr;
    void* pPEMReadBIOX509              = nullptr;
    void* pX509Free                    = nullptr;
    void* pPEMReadBIOPrivateKey        = nullptr;
    void* pEVPPKEYFree                 = nullptr;
    void* pERRClearError               = nullptr;

    void* pGnuTLSInit               = nullptr;
    void* pGnuTLSDeinit             = nullptr;
    void* pGnuTLSHandshake          = nullptr;
    void* pGnuTLSRecordRecv         = nullptr;
    void* pGnuTLSRecordSend         = nullptr;
    void* pGnuTLSBye                = nullptr;
    void* pGnuTLSSetDefaultPriority = nullptr;
    void* pGnuTLSPrioritySetDirect  = nullptr;
    void* pGnuTLSCredentialsSet     = nullptr;
    void* pGnuTLSServerNameSet      = nullptr;

    void* pGnuTLSCertificateAllocate       = nullptr;
    void* pGnuTLSCertificateFree           = nullptr;
    void* pGnuTLSCertificateSetTrustMem    = nullptr;
    void* pGnuTLSCertificateSetTrustFile   = nullptr;
    void* pGnuTLSCertificateSetKeyMem      = nullptr;
    void* pGnuTLSCertificateSetSystemTrust = nullptr;
    void* pGnuTLSSessionSetVerifyCert      = nullptr;

    void* pGnuTLSTransportSetErrnoFunction = nullptr;
    void* pGnuTLSTransportSetPtr           = nullptr;
    void* pGnuTLSTransportSetPullFunction  = nullptr;
    void* pGnuTLSTransportSetPushFunction  = nullptr;

    void* pGnuTLSStrError                    = nullptr;
    void* pGnuTLSProtocolGetVersion          = nullptr;
    void* pGnuTLSProtocolGetName             = nullptr;
    void* pGnuTLSCipherSuiteGet              = nullptr;
    void* pGnuTLSALPNSetProtocols            = nullptr;
    void* pGnuTLSALPNGetSelectedProtocol     = nullptr;
    void* pGnuTLSCertificateServerSetRequest = nullptr;
};

struct TlsBackend::Internal : TlsProviderRuntime
{
    Result loadSchannelRuntime();
    Result loadSecureTransportRuntime();
    Result loadGnuTLSRuntime();
    Result loadOpenSSLRuntime();

    void* findProviderSymbol(TlsBackendKind kind, void* library, const char* name) const;
    void* findOpenSSLProviderSymbol(const char* name) const;

#if SC_TLS_ENABLE_TEST_HOOKS
    unsigned secureTransportFailureForTest = 0;

    size_t importedRootsForTest = 0;
    size_t releasedRootsForTest = 0;

    unsigned hiddenSymbolForTest = 0;

    TlsBackendKind hiddenSymbolBackendForTest = TlsBackendKind::None;

    bool hideMemoryOnlyImportForTest = false;

#if SC_PLATFORM_WINDOWS
    size_t schannelIdentitySetupEntriesForTest   = 0;
    size_t schannelKeyAcquisitionAttemptsForTest = 0;
#endif

    static const char* hiddenSymbolNameForTest(unsigned symbol)
    {
        switch (symbol)
        {
        case 1: return "SSL_CTX_set_default_verify_paths";
        case 2: return "SSL_ctrl";
        case 3: return "SSL_shutdown";
        case 4: return "SSLCopyPeerTrust";
        case 5: return "SecTrustSetAnchorCertificates";
        case 6: return "SecTrustSetAnchorCertificatesOnly";
        case 7: return "SecTrustEvaluateWithError";
        case 8: return "CFErrorGetCode";
        default: return "";
        }
    }
#endif

    bool failsForTest(unsigned failure) const
    {
#if SC_TLS_ENABLE_TEST_HOOKS
        return secureTransportFailureForTest == failure;
#else
        (void)failure;
        return false;
#endif
    }

    template <typename Function, typename... Arguments>
    int32_t secureTransportCall(unsigned failure, Function function, Arguments... arguments) const
    {
        return failsForTest(failure) ? -50 : function(arguments...);
    }

    int32_t secureTransportHandshake(void* context) const;
};

// InternalOpaque::construct() calls AlignedStorage::reinterpret_as<Internal>(), which statically checks this size.

template <>
void TlsBackend::InternalOpaque::construct(Handle& buffer)
{
    placementNew(buffer.reinterpret_as<Object>());
}

template <>
void TlsBackend::InternalOpaque::destruct(Object& object)
{
    object.~Object();
}

struct TlsConnection::Internal
{
    static constexpr size_t SchannelHandleStorageSize    = 32;
    static constexpr size_t SchannelEncryptedStorageSize = 32 * 1024;
    static constexpr size_t SchannelPlaintextStorageSize = 16 * 1024;

    static constexpr size_t OpenSSLServerNameContextCapacity = 8;

    static constexpr size_t ALPNStorageSize = 512;

    static constexpr size_t GnuTLSOutputStorageSize = 16 * 1024;
    static constexpr size_t GnuTLSInputStorageSize  = 16 * 1024;

    struct SchannelState
    {
        alignas(void*) unsigned char credentialsStorage[SchannelHandleStorageSize];
        alignas(void*) unsigned char contextStorage[SchannelHandleStorageSize];

#if defined(SC_TLS_SCHANNEL_MESSAGES)
        CredHandle     alternateCredentials;
        TlsClientHello hello;
        bool           alternateInitialized;
        bool           selectingVersion;

        TlsSchannelKeys keys;
        size_t          messageSize;
        bool            messages;
        bool            fatalAlert;
        bool            sentCompatibility;

        void clearMessages(size_t alertSize = 0)
        {
            keys.close();
            fatalAlert = alertSize != 0;
            // BCrypt operates in place. Intermediate bytes can remain in any of the three buffers.
            SecureZeroMemory(inputStorage, sizeof(inputStorage));
            SecureZeroMemory(plaintextStorage, sizeof(plaintextStorage));
            SecureZeroMemory(outputStorage + alertSize, sizeof(outputStorage) - alertSize);
            inputSize = plaintextSize = plaintextOffset = messageSize = 0;
            outputOffset                                              = 0;
            outputSize                                                = alertSize;
            controlPending                                            = false;
        }
#endif
        bool credentialsInitialized;
        bool contextInitialized;
        bool server;
        bool shutdownStarted;

        bool controlPending;
        bool controlNeedsInput;

        StringSpan clientTarget;

        void* certificateStore;
        void* certificateContext;

        size_t borrowedKey;

        bool callerFreesBorrowedKey;

        uint32_t headerSize;
        uint32_t trailerSize;
        uint32_t maximumMessageSize;

        char   inputStorage[SchannelEncryptedStorageSize];
        size_t inputSize;
        size_t controlInputSize;

        char   outputStorage[SchannelEncryptedStorageSize];
        size_t outputOffset;
        size_t outputSize;

        char   plaintextStorage[SchannelPlaintextStorageSize];
        size_t plaintextOffset;
        size_t plaintextSize;
    };

    struct OpenSSLState
    {
        void* serverNameContexts[OpenSSLServerNameContextCapacity];

        Span<TlsServerNameCertificate> serverNameCertificates;

        unsigned char alpnStorage[ALPNStorageSize];
        size_t        alpnStorageSize;
    };

    struct BufferedState
    {
        unsigned char alpnStorage[ALPNStorageSize];
        size_t        alpnStorageSize;

        char   outputStorage[GnuTLSOutputStorageSize];
        size_t outputOffset;
        size_t outputSize;

        char   inputStorage[GnuTLSInputStorageSize];
        size_t inputOffset;
        size_t inputSize;

        bool customTrustRequired  = false;
        bool customTrustVerified  = false;
        bool verificationDisabled = false;
    };

#if SC_TLS_ENABLE_TEST_HOOKS
    static constexpr size_t TestStorageSize = 3 * sizeof(size_t);
#else
    static constexpr size_t TestStorageSize = 0;
#endif

    static constexpr size_t WindowsStorageSize = InternalDefinition::Windows - 4 * sizeof(void*) - TestStorageSize;
    static constexpr size_t AppleStorageSize   = InternalDefinition::Apple - 4 * sizeof(void*) - TestStorageSize;
    static constexpr size_t LinuxStorageSize   = InternalDefinition::Linux - 4 * sizeof(void*) - TestStorageSize;
    static constexpr size_t DefaultStorageSize = InternalDefinition::Default - 4 * sizeof(void*) - TestStorageSize;

#if SC_PLATFORM_WINDOWS
    static constexpr size_t StorageSize = WindowsStorageSize;
#elif SC_PLATFORM_APPLE
    static constexpr size_t StorageSize = AppleStorageSize;
#elif SC_PLATFORM_LINUX
    static constexpr size_t StorageSize = LinuxStorageSize;
#else
    static constexpr size_t StorageSize = DefaultStorageSize;
#endif

    Internal() { clear(); }

    void activate(TlsBackendKind kind)
    {
        clear();
        switch (kind)
        {
        case TlsBackendKind::Schannel: placementNew(schannel()); break;
        case TlsBackendKind::OpenSSL3: placementNew(openSSL()); break;
        case TlsBackendKind::SecureTransport:
        case TlsBackendKind::GnuTLS: placementNew(buffered()); break;
        default: break;
        }
    }

    void clear()
    {
        backendContext  = nullptr;
        backendSession  = nullptr;
        backendReadBIO  = nullptr;
        backendWriteBIO = nullptr;
        memset(storage, 0, sizeof(storage));
    }

    SchannelState&       schannel() { return *reinterpret_cast<SchannelState*>(storage); }
    const SchannelState& schannel() const { return *reinterpret_cast<const SchannelState*>(storage); }

    OpenSSLState& openSSL() { return *reinterpret_cast<OpenSSLState*>(storage); }

    BufferedState&       buffered() { return *reinterpret_cast<BufferedState*>(storage); }
    const BufferedState& buffered() const { return *reinterpret_cast<const BufferedState*>(storage); }

    static_assert(sizeof(SchannelState) <= WindowsStorageSize, "TlsConnection Windows backend storage too small");
    static_assert(sizeof(BufferedState) <= AppleStorageSize, "TlsConnection Apple buffered backend storage too small");
    static_assert(sizeof(OpenSSLState) <= LinuxStorageSize, "TlsConnection Linux OpenSSL backend storage too small");
    static_assert(sizeof(OpenSSLState) <= WindowsStorageSize,
                  "TlsConnection Windows OpenSSL backend storage too small");
    static_assert(sizeof(BufferedState) <= LinuxStorageSize, "TlsConnection Linux buffered backend storage too small");

    void* backendContext  = nullptr;
    void* backendSession  = nullptr;
    void* backendReadBIO  = nullptr;
    void* backendWriteBIO = nullptr;

#if SC_TLS_ENABLE_TEST_HOOKS
    size_t observedWriteCalls = 0;
    size_t observedWriteBytes = 0;
    size_t observeWrites      = 0;
#endif

    alignas(void*) unsigned char storage[StorageSize];
};

template <>
void TlsConnection::InternalOpaque::construct(Handle& buffer)
{
    placementNew(buffer.reinterpret_as<Object>());
}

template <>
void TlsConnection::InternalOpaque::destruct(Object& object)
{
    object.~Object();
}

namespace
{
static bool tlsVersionAtLeast(TlsVersion available, TlsVersion required)
{
    if (required == TlsVersion::Unknown)
    {
        return true;
    }
    return static_cast<uint8_t>(available) >= static_cast<uint8_t>(required);
}

static bool isSupportedMinimumTlsVersion(TlsVersion version)
{
    return version == TlsVersion::TLS12 or version == TlsVersion::TLS13;
}

static bool isSupportedMaximumTlsVersion(TlsVersion version)
{
    return version == TlsVersion::Unknown or isSupportedMinimumTlsVersion(version);
}

static bool capabilitiesSatisfy(TlsBackendCapabilities capabilities, const TlsBackendOptions& options)
{
    if (not isSupportedMinimumTlsVersion(options.minimumVersion))
    {
        return false;
    }
    if (options.requireClient and not capabilities.supportsClient)
    {
        return false;
    }
    if (options.requireServer and not capabilities.supportsServer)
    {
        return false;
    }
    const TlsVersion highestVersion = capabilities.supportsTLS13   ? TlsVersion::TLS13
                                      : capabilities.supportsTLS12 ? TlsVersion::TLS12
                                                                   : TlsVersion::Unknown;
    return tlsVersionAtLeast(highestVersion, options.minimumVersion);
}

static bool hasImplementedConnectionPump(TlsBackendKind backend)
{
    return backend == TlsBackendKind::Schannel or backend == TlsBackendKind::SecureTransport or
           backend == TlsBackendKind::GnuTLS or backend == TlsBackendKind::OpenSSL3;
}

#if SC_PLATFORM_WINDOWS
static void closeLibrary(void*& library)
{
    if (library != nullptr)
    {
        HMODULE module = nullptr;
        static_assert(sizeof(module) == sizeof(library), "HMODULE size");
        memcpy(&module, &library, sizeof(module));
        (void)::FreeLibrary(module);
        library = nullptr;
    }
}

static void* loadLibrary(const char* name)
{
    HMODULE module = ::LoadLibraryA(name);
    void*   result = nullptr;
    memcpy(&result, &module, sizeof(result));
    return result;
}

static bool hasSymbol(void* library, const char* name)
{
    if (library == nullptr)
    {
        return false;
    }
    HMODULE module = nullptr;
    memcpy(&module, &library, sizeof(module));
    return ::GetProcAddress(module, name) != nullptr;
}

static void* loadSymbol(void* library, const char* name)
{
    if (library == nullptr)
    {
        return nullptr;
    }
    HMODULE module = nullptr;
    memcpy(&module, &library, sizeof(module));
    void* result = nullptr;
    auto  symbol = ::GetProcAddress(module, name);
    memcpy(&result, &symbol, sizeof(result));
    return result;
}
#elif SC_PLATFORM_APPLE || SC_PLATFORM_LINUX

static void closeLibrary(void*& library)
{
    if (library != nullptr)
    {
        (void)::dlclose(library);
        library = nullptr;
    }
}

static void* loadLibrary(const char* name) { return ::dlopen(name, RTLD_NOW); }

static bool hasSymbol(void* library, const char* name)
{
    return library != nullptr and ::dlsym(library, name) != nullptr;
}

static void* loadSymbol(void* library, const char* name)
{
    return library == nullptr ? nullptr : ::dlsym(library, name);
}
#else
static void  closeLibrary(void*&) {}
static void* loadSymbol(void*, const char*) { return nullptr; }
#endif

template <typename Function>
static Function tlsFunction(void* symbol)
{
    Function function = nullptr;
    memcpy(&function, &symbol, sizeof(function));
    return function;
}

static void compactTlsQueue(char* storage, size_t& offset, size_t& size)
{
    if (offset == 0)
    {
        return;
    }
    if (offset >= size)
    {
        offset = 0;
        size   = 0;
        return;
    }
    const size_t remaining = size - offset;
    memmove(storage, storage + offset, remaining);
    offset = 0;
    size   = remaining;
}

} // namespace

void* TlsBackend::Internal::findProviderSymbol(TlsBackendKind kind, void* library, const char* name) const
{
#if SC_TLS_ENABLE_TEST_HOOKS
    if ((kind == hiddenSymbolBackendForTest and hiddenSymbolForTest != 0 and
         strcmp(name, hiddenSymbolNameForTest(hiddenSymbolForTest)) == 0) or
        (kind == TlsBackendKind::SecureTransport and hideMemoryOnlyImportForTest and
         strcmp(name, "kSecImportToMemoryOnly") == 0))
        return nullptr;
#else
    (void)kind;
#endif
    return loadSymbol(library, name);
}

struct TlsConnectionPrivate
{
    explicit TlsConnectionPrivate(TlsConnection& value)
        : connection(&value), backend(value.backend), state(value.state), info(value.info),
          receivedCloseNotify(value.receivedCloseNotify), sentCloseNotify(value.sentCloseNotify),
          backendContext(value.internal.get().backendContext), backendSession(value.internal.get().backendSession),
          backendReadBIO(value.internal.get().backendReadBIO), backendWriteBIO(value.internal.get().backendWriteBIO),
          internal(value.internal)
    {}

    void                 closeOpenSSL();
    [[nodiscard]] Result startOpenSSL(const TlsClientOptions* client, const TlsServerOptions* server);
    [[nodiscard]] Result startOpenSSLClient(const TlsClientOptions& options);
    [[nodiscard]] Result startOpenSSLServer(const TlsServerOptions& options);
    [[nodiscard]] Result consumeOpenSSLEncrypted(Span<const char> bytes, size_t& consumed);
    [[nodiscard]] Result produceOpenSSLEncrypted(Span<char> output, size_t& produced);
    [[nodiscard]] Result consumeOpenSSLPlaintext(Span<const char> bytes, size_t& consumed);
    [[nodiscard]] Result produceOpenSSLPlaintext(Span<char> output, size_t& produced);
    [[nodiscard]] Result closeOpenSSLNotify(bool& complete);

#if defined(SC_TLS_SCHANNEL_MESSAGES)
    [[nodiscard]] Result schannel13Error(TlsError error = TlsError::ConnectionSchannelReceivedInvalidTLSMessage);
    [[nodiscard]] Result schannel13RecordError(char description);
    [[nodiscard]] Result schannel13Emit(char type, const char* data, size_t size);
    [[nodiscard]] Result schannel13Step();
    [[nodiscard]] Result schannel13Read();
    [[nodiscard]] Result schannel13Messages(const char* data, size_t size);
#endif
    void                 closeSchannel();
    [[nodiscard]] Result startSchannelClient(const TlsClientOptions& options);
    [[nodiscard]] Result prepareSchannelRoots(const TlsClientOptions& options);
    [[nodiscard]] Result verifySchannelPeer();
    [[nodiscard]] Result startSchannelServer(const TlsServerOptions& options);
    [[nodiscard]] Result startSchannelBorrowedServer(const TlsServerOptions& options);
    [[nodiscard]] Result consumeSchannelEncrypted(Span<const char> bytes, size_t& consumed);
    [[nodiscard]] Result advanceSchannelHandshake(bool postHandshake, bool& complete);
    [[nodiscard]] Result progressSchannelControl();
    [[nodiscard]] Result produceSchannelEncrypted(Span<char> output, size_t& produced);
    [[nodiscard]] Result consumeSchannelPlaintext(Span<const char> bytes, size_t& consumed);
    [[nodiscard]] Result produceSchannelPlaintext(Span<char> output, size_t& produced);
    [[nodiscard]] Result closeSchannelNotify(bool& complete);

    void                 closeSecureTransport();
    [[nodiscard]] Result createSecureTransportContext(bool server);
    [[nodiscard]] Result setupSecureTransportIO(TlsError ioError, TlsError connectionError);
    [[nodiscard]] Result setupSecureTransportVersions(TlsError minimumError, TlsError maximumError);
    [[nodiscard]] Result startSecureTransportClient(const TlsClientOptions& options);
    [[nodiscard]] Result startSecureTransportServer(const TlsServerOptions& options);
    [[nodiscard]] Result verifySecureTransportPeer();
    [[nodiscard]] Result consumeSecureTransportEncrypted(Span<const char> bytes, size_t& consumed);
    [[nodiscard]] Result produceSecureTransportEncrypted(Span<char> output, size_t& produced);
    [[nodiscard]] Result consumeSecureTransportPlaintext(Span<const char> bytes, size_t& consumed);
    [[nodiscard]] Result produceSecureTransportPlaintext(Span<char> output, size_t& produced);
    [[nodiscard]] Result closeSecureTransportNotify(bool& complete);

    void                 closeGnuTLS();
    [[nodiscard]] Result startGnuTLS(const TlsClientOptions* client, const TlsServerOptions* server);
    [[nodiscard]] Result startGnuTLSClient(const TlsClientOptions& options);
    [[nodiscard]] Result startGnuTLSServer(const TlsServerOptions& options);
    [[nodiscard]] Result consumeGnuTLSEncrypted(Span<const char> bytes, size_t& consumed);
    [[nodiscard]] Result produceGnuTLSEncrypted(Span<char> output, size_t& produced);
    [[nodiscard]] Result consumeGnuTLSPlaintext(Span<const char> bytes, size_t& consumed);
    [[nodiscard]] Result produceGnuTLSPlaintext(Span<char> output, size_t& produced);
    [[nodiscard]] Result closeGnuTLSNotify(bool& complete);

    static int openSSLSelectALPNCallback(void* session, const unsigned char** output, unsigned char* outputLength,
                                         const unsigned char* input, unsigned int inputLength, void* argument);
    static int openSSLSelectServerNameCallback(void* session, int* alert, void* argument);

    static ssize_t gnuTLSPullCallback(void* transport, void* data, size_t size);
    static ssize_t gnuTLSPushCallback(void* transport, const void* data, size_t size);

    static int32_t secureTransportReadCallback(const void* transport, void* data, size_t* dataLength);
    static int32_t secureTransportWriteCallback(const void* transport, const void* data, size_t* dataLength);

    TlsConnection* connection;

    TlsBackend*&        backend;
    TlsConnectionState& state;
    TlsBackendInfo&     info;

    bool& receivedCloseNotify;
    bool& sentCloseNotify;

    void*& backendContext;
    void*& backendSession;
    void*& backendReadBIO;
    void*& backendWriteBIO;

    TlsConnection::InternalOpaque& internal;

    static constexpr size_t SchannelHandleStorageSize    = TlsConnection::Internal::SchannelHandleStorageSize;
    static constexpr size_t SchannelEncryptedStorageSize = TlsConnection::Internal::SchannelEncryptedStorageSize;
    static constexpr size_t SchannelPlaintextStorageSize = TlsConnection::Internal::SchannelPlaintextStorageSize;

    static constexpr size_t OpenSSLServerNameContextCapacity =
        TlsConnection::Internal::OpenSSLServerNameContextCapacity;

    static constexpr size_t ALPNStorageSize = TlsConnection::Internal::ALPNStorageSize;

    static constexpr size_t GnuTLSOutputStorageSize = TlsConnection::Internal::GnuTLSOutputStorageSize;
    static constexpr size_t GnuTLSInputStorageSize  = TlsConnection::Internal::GnuTLSInputStorageSize;
};

// A successful backend load installs a complete table. Active connections prevent unloading it.
struct TlsConnectionVTable
{
    void (TlsConnectionPrivate::*close)();
    Result (TlsConnectionPrivate::*startClient)(const TlsClientOptions&);
    Result (TlsConnectionPrivate::*startServer)(const TlsServerOptions&);
    Result (TlsConnectionPrivate::*consumeEncrypted)(Span<const char>, size_t&);
    Result (TlsConnectionPrivate::*produceEncrypted)(Span<char>, size_t&);
    Result (TlsConnectionPrivate::*consumePlaintext)(Span<const char>, size_t&);
    Result (TlsConnectionPrivate::*producePlaintext)(Span<char>, size_t&);
    Result (TlsConnectionPrivate::*closeNotify)(bool&);
};

static Result encodeALPNProtocols(Span<StringSpan> protocols, Span<unsigned char> output, size_t& encoded)
{
    encoded = 0;
    for (StringSpan protocol : protocols)
    {
        SC_TRY(
            checkTls(protocol.getEncoding() != StringEncoding::Utf16, TlsError::ConnectionOpenSSLALPNProtocolNotUTF16));
        SC_TRY(checkTls(not protocol.isEmpty(), TlsError::ConnectionOpenSSLALPNProtocolEmpty));
        SC_TRY(checkTls(protocol.sizeInBytes() <= 255, TlsError::ConnectionOpenSSLALPNProtocolTooLong));
        SC_TRY(checkTls(encoded + protocol.sizeInBytes() + 1 <= output.sizeInElements(),
                        TlsError::ConnectionOpenSSLALPNProtocolStorageTooSmall));

        output[encoded] = static_cast<unsigned char>(protocol.sizeInBytes());
        encoded += 1;
        memcpy(output.data() + encoded, protocol.bytesWithoutTerminator(), protocol.sizeInBytes());
        encoded += protocol.sizeInBytes();
    }
    return Result(true);
}

#include "Internal/TlsPem.inl"

#include "Internal/TlsGnuTLS.inl"
#include "Internal/TlsOpenSSL.inl"
#if SC_PLATFORM_WINDOWS
#include "Internal/TlsSchannel.inl"
#include "Internal/TlsSchannelProvision.inl"
#if SC_TLS_ENABLE_TEST_HOOKS || (defined(SC_TLS_ENABLE_MANAGED_PEM) && SC_TLS_ENABLE_MANAGED_PEM)
#include "Internal/TlsSchannelImport.inl"
#endif
#elif SC_PLATFORM_APPLE
#include "Internal/TlsSecureTransport.inl"
#endif

TlsBackend::TlsBackend() {}

TlsBackend::~TlsBackend()
{
    if (isInitialized())
    {
        (void)close();
    }
}

static bool validProvisionOptions(const TlsProvisionOptions& options)
{
    if (options.persistence == TlsPersistence::MemoryOnly)
        return options.name.isEmpty() and options.binding == nullptr;
    if (options.persistence != TlsPersistence::ExistingOnly and options.persistence != TlsPersistence::AllowIfRequired)
        return false;

    const auto   name  = options.name;
    const size_t width = StringEncodingGetSize(name.getEncoding());
    if (name.isEmpty() or name.sizeInBytes() > 255 * width or name.sizeInBytes() % width != 0)
        return false;
    // Command-line arguments may be UTF-16LE on Windows. Do not truncate non-ASCII names.
    const char* bytes = name.bytesWithoutTerminator();
    for (size_t i = 0; i < name.sizeInBytes(); i += width)
    {
        if (width == 2 and bytes[i + 1] != 0)
            return false;
        const char c = bytes[i];
        if ((c >= 'A' and c <= 'Z') or (c >= 'a' and c <= 'z') or (c >= '0' and c <= '9'))
            continue;
        if (i == 0 or (c != '.' and c != '_' and c != '-'))
            return false;
    }
    return true;
}

static Result finishProvision(TlsProvisionReport& report, Result primary)
{
    report.primary = primary;
    if (primary and report.cleanup)
        report.phase = TlsProvisionPhase::Ready;
    return primary ? report.cleanup : primary;
}

Result TlsServerCredentials::provision(Span<const char> chain, Span<const char> key, const TlsProvisionOptions& options)
{
    TlsProvisionReport report;
    const auto         prepare = [&]() -> Result
    {
        SC_TRY(checkTls(identity.certificate.empty(), TlsError::ServerCredentialsBusy));
        SC_TRY(checkTls(validProvisionOptions(options), TlsError::ServerProvisionOptionsInvalid));
        const size_t width = StringEncodingGetSize(options.name.getEncoding());
        for (size_t i = 0; i < options.name.sizeInBytes(); i += width)
            report.name[i / width] = options.name.bytesWithoutTerminator()[i];
        SC_TRY(checkTls(not chain.empty() and not key.empty(), TlsError::ServerIdentityInvalid));
        bool supported =
            options.backend == TlsBackendKind::Auto or TlsBackend::capabilitiesOf(options.backend).supportsServer;
#if SC_PLATFORM_APPLE
        supported = supported or options.backend == TlsBackendKind::NetworkFramework;
#endif
        SC_TRY(checkTls(supported, TlsError::ServerProvisionUnsupported));
#if SC_PLATFORM_WINDOWS
        if (options.backend != TlsBackendKind::OpenSSL3)
        {
            SC_TRY(checkTls(options.persistence != TlsPersistence::MemoryOnly, TlsError::ServerProvisionUnsupported));
            TlsSchannelProvision           provision;
            TlsSchannelProvision::NamedKey named{provision};
            return provision.prepare(*this, chain, key, report, named, options.persistence, options.binding);
        }
#endif
#if SC_PLATFORM_WINDOWS || SC_PLATFORM_APPLE || SC_PLATFORM_LINUX
        SC_TRY(checkTls(options.binding == nullptr, TlsError::ServerProvisionOptionsInvalid));
        identity.certificate = chain;
        identity.privateKey  = key;
        return Result(true);
#else
        return Result::Error(TlsResultCategory, TlsError::ServerProvisionUnsupported);
#endif
    };
    const Result result = finishProvision(report, prepare());
    if (options.report)
        *options.report = report;
    return result;
}

#if defined(SC_TLS_ENABLE_MANAGED_PEM) && SC_TLS_ENABLE_MANAGED_PEM
#include "Internal/TlsManagedPem.inl"
#endif

Result TlsServerCredentials::close()
{
    identity = {};
    return Result(true);
}

Result TlsServerOptions::setIdentity(TlsServerCredentials& credentials) { return setIdentity(credentials.identity); }

Result TlsServerOptions::setIdentity(const TlsServerIdentity& identity)
{
    const bool archive = not identity.pkcs12.empty();
    const bool named   = not identity.keyName.isEmpty();
    const bool pem     = not identity.privateKey.empty();
    if (archive)
    {
        SC_TRY(checkTls(not named and not pem and identity.certificate.empty() and identity.intermediates.empty(),
                        TlsError::ServerIdentityInvalid));
    }
    else
    {
        SC_TRY(checkTls(not identity.certificate.empty() and named != pem and identity.password.isEmpty() and
                            (named or identity.intermediates.empty()),
                        TlsError::ServerIdentityInvalid));
        for (auto intermediate : identity.intermediates)
        {
            SC_TRY(checkTls(not intermediate.empty(), TlsError::ServerIdentityInvalid));
        }
    }

    certificate              = {};
    pkcs12Identity           = {};
    schannelBorrowedIdentity = {};
    if (archive)
    {
        pkcs12Identity.data     = identity.pkcs12;
        pkcs12Identity.password = identity.password;
    }
    else if (named)
    {
        schannelBorrowedIdentity.leafCertificateDer          = identity.certificate;
        schannelBorrowedIdentity.intermediateCertificatesDer = identity.intermediates;
        schannelBorrowedIdentity.keyName                     = identity.keyName;
    }
    else
    {
        certificate.pemCertificateChain = identity.certificate;
        certificate.pemPrivateKey       = identity.privateKey;
    }
    return Result(true);
}

StringSpan TlsBackend::nameOf(TlsBackendKind backend)
{
    switch (backend)
    {
    case TlsBackendKind::Auto: return "Auto";
    case TlsBackendKind::None: return "None";
    case TlsBackendKind::Schannel: return "Schannel";
    case TlsBackendKind::SecureTransport: return "SecureTransport";
    case TlsBackendKind::NetworkFramework: return "Network.framework";
    case TlsBackendKind::GnuTLS: return "GnuTLS";
    case TlsBackendKind::OpenSSL3: return "OpenSSL3";
    }
    return "Unknown";
}

TlsBackendCapabilities TlsBackend::capabilitiesOf(TlsBackendKind backend)
{
    TlsBackendCapabilities capabilities;
#if SC_PLATFORM_WINDOWS
    const bool native = backend == TlsBackendKind::Schannel;
#elif SC_PLATFORM_APPLE
    const bool native = backend == TlsBackendKind::SecureTransport;
#else
    const bool native = false;
#endif
    bool portable = false;
#if SC_PLATFORM_LINUX || SC_PLATFORM_APPLE || SC_PLATFORM_WINDOWS
    portable = backend == TlsBackendKind::OpenSSL3;
#if SC_PLATFORM_LINUX
    portable = portable or backend == TlsBackendKind::GnuTLS;
#endif
#else
    (void)backend;
#endif
    capabilities.supportsClient = native or portable;
    capabilities.supportsServer = native or portable;
    capabilities.supportsTLS12  = native or portable;
    capabilities.supportsTLS13  = portable;
#if defined(SC_TLS_SCHANNEL_MESSAGES)
    if (native)
        capabilities.supportsTLS13 = true;
#endif
    capabilities.supportsALPN           = portable;
    capabilities.supportsWriteHalfClose = portable;
    return capabilities;
}

bool TlsBackend::canSatisfy(TlsBackendKind backend, const TlsBackendOptions& options)
{
    if (backend == TlsBackendKind::Auto or backend == TlsBackendKind::None or not hasImplementedConnectionPump(backend))
    {
        return false;
    }
    return capabilitiesSatisfy(capabilitiesOf(backend), options);
}

Result TlsBackend::init(const TlsBackendOptions& options)
{
    SC_TRY(checkTls(not isInitialized(), TlsError::BackendAlreadyInitialized));
    SC_TRY(
        checkTls(isSupportedMinimumTlsVersion(options.minimumVersion), TlsError::BackendMinimumTLSVersionNotSupported));
    if (options.backend == TlsBackendKind::None)
    {
        return Result::Error(TlsResultCategory, TlsError::BackendNoBackendRequested);
    }

    if (options.backend != TlsBackendKind::Auto)
    {
        SC_TRY(checkTls(hasImplementedConnectionPump(options.backend),
                        TlsError::BackendRequestedBackendConnectionPumpNotImplemented));
        SC_TRY(checkTls(canSatisfy(options.backend, options), TlsError::BackendRequestedBackendCannotSatisfyOptions));
        return tryLoad(options.backend, options);
    }

#if SC_PLATFORM_WINDOWS
    static constexpr TlsBackendKind autoPriority[] = {
        TlsBackendKind::Schannel,
    };
#elif SC_PLATFORM_APPLE
    static constexpr TlsBackendKind autoPriority[] = {
        TlsBackendKind::SecureTransport,
        TlsBackendKind::OpenSSL3,
    };
#elif SC_PLATFORM_LINUX
    static constexpr TlsBackendKind autoPriority[] = {
        TlsBackendKind::GnuTLS,
        TlsBackendKind::OpenSSL3,
    };
#endif
#if SC_PLATFORM_WINDOWS || SC_PLATFORM_APPLE || SC_PLATFORM_LINUX
    Result firstFailure(true);
    for (TlsBackendKind candidate : autoPriority)
    {
        if (not canSatisfy(candidate, options))
        {
            continue;
        }
        Result loaded = tryLoad(candidate, options);
        if (loaded)
        {
            return Result(true);
        }
        if (firstFailure)
        {
            firstFailure = loaded;
        }
        unload();
    }
    if (not firstFailure)
    {
        return firstFailure;
    }
#else
    (void)options;
#endif
    return Result::Error(TlsResultCategory, TlsError::BackendNoUsableTLSBackendAvailable);
}

Result TlsBackend::close()
{
    SC_TRY(checkTls(activeConnections == 0, TlsError::BackendActiveConnectionsClosedFirst));
    unload();
    return Result(true);
}

Result TlsBackend::tryLoad(TlsBackendKind backend, const TlsBackendOptions& options)
{
    Internal& data = internal.get();

    SC_TRY(checkTls(canSatisfy(backend, options), TlsError::BackendBackendCannotSatisfyOptions));
    unload();
    auto unloadOnFailure = MakeDeferred([this] { unload(); });

    switch (backend)
    {
    case TlsBackendKind::GnuTLS:
        SC_TRY(data.loadGnuTLSRuntime());
        data.connectionVTable = &GnuTLSConnectionVTable;
        break;
    case TlsBackendKind::OpenSSL3:
        SC_TRY(data.loadOpenSSLRuntime());
        data.connectionVTable = &OpenSSLConnectionVTable;
        break;
#if SC_PLATFORM_APPLE
    case TlsBackendKind::SecureTransport:
        SC_TRY(data.loadSecureTransportRuntime());
        data.connectionVTable = &SecureTransportConnectionVTable;
        break;
#endif
#if SC_PLATFORM_WINDOWS
    case TlsBackendKind::Schannel:
        SC_TRY(data.loadSchannelRuntime());
        data.connectionVTable = &SchannelConnectionVTable;
        break;
#endif
    case TlsBackendKind::NetworkFramework:
        return Result::Error(TlsResultCategory, TlsError::BackendNetworkFrameworkUsesPrivateTransportOwnedAdapter);
    case TlsBackendKind::Auto:
    case TlsBackendKind::None: return Result::Error(TlsResultCategory, TlsError::BackendInvalidExplicitBackend);
    default: return Result::Error(TlsResultCategory, TlsError::BackendUnsupportedBackend);
    }

    TlsBackendCapabilities loadedCapabilities = capabilitiesOf(backend);
#if defined(SC_TLS_SCHANNEL_MESSAGES)
    if (backend == TlsBackendKind::Schannel)
    {
        TlsSchannelKeys probe = {};
        loadedCapabilities.supportsTLS13 =
            data.schannelRuntime == TlsSchannelCredentialRuntime::ModernTLS13 and probe.open();
        probe.close();
    }
#endif
#if SC_PLATFORM_APPLE
    if (backend == TlsBackendKind::SecureTransport)
    {
        loadedCapabilities.supportsServer =
            data.pCoreFoundationBooleanTrue != nullptr and data.pSecurityImportToMemoryOnly != nullptr;
    }
#endif
    if (backend == TlsBackendKind::SecureTransport and options.requireServer)
    {
        SC_TRY(
            checkTls(loadedCapabilities.supportsServer, TlsError::BackendSecureTransportMemoryPKCS12ImportUnavailable));
    }
    SC_TRY(
        checkTls(capabilitiesSatisfy(loadedCapabilities, options), TlsError::BackendLoadedBackendCannotSatisfyOptions));

    capabilities           = loadedCapabilities;
    info.backend           = backend;
    info.backendName       = nameOf(backend);
    info.negotiatedVersion = TlsVersion::Unknown;
    unloadOnFailure.disarm();
    return Result(true);
}

void TlsBackend::unload()
{
    Internal& data = internal.get();
#if SC_TLS_ENABLE_TEST_HOOKS
    data.secureTransportFailureForTest = 0;
    data.importedRootsForTest          = 0;
    data.releasedRootsForTest          = 0;
#endif

    closeLibrary(data.platformLibrary2);
    closeLibrary(data.platformLibrary1);
    closeLibrary(data.secondaryLibrary);
    closeLibrary(data.primaryLibrary);
    info                                   = {};
    capabilities                           = {};
    static_cast<TlsProviderRuntime&>(data) = {};
}

TlsConnection::TlsConnection() = default;

TlsConnection::~TlsConnection()
{
    if (backend != nullptr)
    {
        (void)close();
    }
}

Result TlsConnection::init(TlsBackend& backendValue)
{
    SC_TRY(checkTls(backend == nullptr, TlsError::ConnectionAlreadyInitialized));
    SC_TRY(checkTls(backendValue.isInitialized(), TlsError::ConnectionBackendNotInitialized));
    backend             = &backendValue;
    state               = TlsConnectionState::Idle;
    info                = backendValue.getInfo();
    receivedCloseNotify = false;
    sentCloseNotify     = false;
    internal.get().activate(info.backend);
    backendValue.activeConnections++;
    return Result(true);
}

void TlsConnection::releaseBackendBorrow()
{
    if (backend != nullptr)
    {
        if (backend->activeConnections > 0)
        {
            backend->activeConnections--;
        }
        backend = nullptr;
    }
}

#if SC_TLS_ENABLE_TEST_HOOKS
#include "Internal/TlsTestHooks.inl"
#endif

Result TlsConnection::close()
{
    if (backend != nullptr)
    {
        const auto* table = backend->internal.get().connectionVTable;
        (TlsConnectionPrivate(*this).*table->close)();
    }
    internal.get().clear();
    releaseBackendBorrow();
    state               = TlsConnectionState::Closed;
    info                = {};
    receivedCloseNotify = false;
    sentCloseNotify     = false;
    return Result(true);
}

static Result checkTlsVersions(TlsVersion minimum, TlsVersion maximum)
{
    SC_TRY(checkTls(isSupportedMinimumTlsVersion(minimum), TlsError::ConnectionMinimumTLSVersionNotSupported));
    SC_TRY(checkTls(isSupportedMaximumTlsVersion(maximum), TlsError::ConnectionMaximumTLSVersionNotSupported));
    SC_TRY(checkTls(maximum == TlsVersion::Unknown or tlsVersionAtLeast(maximum, minimum),
                    TlsError::ConnectionMaximumTLSVersionLowerThanMinimumTLSVersion));
    return Result(true);
}

Result TlsConnection::startClient(const TlsClientOptions& options)
{
    SC_TRY(checkTls(backend != nullptr, TlsError::ConnectionMissingBackend));
    SC_TRY(checkTls(backend->getCapabilities().supportsClient, TlsError::ConnectionBackendDoesNotSupportClientTLS));
    SC_TRY(checkTlsVersions(options.minimumVersion, options.maximumVersion));
    const auto* table = backend->internal.get().connectionVTable;
    return (TlsConnectionPrivate(*this).*table->startClient)(options);
}

Result TlsConnection::startServer(const TlsServerOptions& options)
{
    SC_TRY(checkTls(backend != nullptr, TlsError::ConnectionMissingBackend));
    const auto& borrowed = options.schannelBorrowedIdentity;
    SC_TRY(checkTls(backend->getKind() == TlsBackendKind::Schannel or
                        (borrowed.leafCertificateDer.empty() and borrowed.intermediateCertificatesDer.empty() and
                         borrowed.keyName.isEmpty()),
                    TlsError::ConnectionSchannelBorrowedIdentityUnsupported));
    SC_TRY(checkTls(backend->getCapabilities().supportsServer, TlsError::ConnectionBackendDoesNotSupportServerTLS));
    SC_TRY(checkTlsVersions(options.minimumVersion, options.maximumVersion));
    const auto* table = backend->internal.get().connectionVTable;
    return (TlsConnectionPrivate(*this).*table->startServer)(options);
}

Result TlsConnection::consumeEncrypted(Span<const char> bytes, size_t& consumed)
{
    consumed = 0;
    SC_TRY(checkTls(state != TlsConnectionState::ClosingSession and state != TlsConnectionState::SessionClosed,
                    TlsError::ConnectionConnectionNotEstablished));
    SC_TRY(checkTls(backend != nullptr, TlsError::ConnectionMissingBackend));

    const auto* table = backend->internal.get().connectionVTable;
    return (TlsConnectionPrivate(*this).*table->consumeEncrypted)(bytes, consumed);
}

Result TlsConnection::produceEncrypted(Span<char> output, size_t& produced)
{
    produced = 0;
    SC_TRY(checkTls(backend != nullptr, TlsError::ConnectionMissingBackend));

    const auto* table = backend->internal.get().connectionVTable;
    return (TlsConnectionPrivate(*this).*table->produceEncrypted)(output, produced);
}

Result TlsConnection::consumePlaintext(Span<const char> bytes, size_t& consumed)
{
    consumed = 0;
    SC_TRY(checkTls(backend != nullptr, TlsError::ConnectionMissingBackend));

    const auto* table = backend->internal.get().connectionVTable;
    return (TlsConnectionPrivate(*this).*table->consumePlaintext)(bytes, consumed);
}

Result TlsConnection::producePlaintext(Span<char> output, size_t& produced)
{
    produced = 0;
    SC_TRY(checkTls(state != TlsConnectionState::ClosingSession and state != TlsConnectionState::SessionClosed,
                    TlsError::ConnectionConnectionNotEstablished));
    SC_TRY(checkTls(backend != nullptr, TlsError::ConnectionMissingBackend));

    const auto* table = backend->internal.get().connectionVTable;
    return (TlsConnectionPrivate(*this).*table->producePlaintext)(output, produced);
}

Result TlsConnection::closeNotify(bool& complete) { return closeWithMode(TlsCloseMode::WriteHalfClose, complete); }

Result TlsConnection::closeSession(bool& complete) { return closeWithMode(TlsCloseMode::Session, complete); }

Result TlsConnection::closeWithMode(TlsCloseMode mode, bool& complete)
{
    complete = false;
    SC_TRY(checkTls(backend != nullptr, TlsError::ConnectionMissingBackend));
    const bool session = mode == TlsCloseMode::Session;
    SC_TRY(checkTls(session or backend->getCapabilities().supportsWriteHalfClose,
                    TlsError::ConnectionWriteHalfCloseUnsupported));
    SC_TRY(checkTls(session or
                        (state != TlsConnectionState::ClosingSession and state != TlsConnectionState::SessionClosed),
                    TlsError::ConnectionConnectionNotEstablished));

    if (sentCloseNotify)
    {
        complete = true;
        state    = session               ? TlsConnectionState::SessionClosed
                   : receivedCloseNotify ? TlsConnectionState::Closed
                                         : TlsConnectionState::Closing;
        return Result(true);
    }
    SC_TRY(checkTls(state == TlsConnectionState::Connected or state == TlsConnectionState::Closing or
                        (session and state == TlsConnectionState::ClosingSession),
                    TlsError::ConnectionConnectionNotEstablished));

    const auto* table  = backend->internal.get().connectionVTable;
    Result      result = (TlsConnectionPrivate(*this).*table->closeNotify)(complete);
    if (result and complete)
    {
        sentCloseNotify = true;
        state           = session               ? TlsConnectionState::SessionClosed
                          : receivedCloseNotify ? TlsConnectionState::Closed
                                                : TlsConnectionState::Closing;
    }
    else if (result and session)
        state = TlsConnectionState::ClosingSession;
    return result;
}

bool TlsConnection::hasBufferedMessageInput() const
{
#if defined(SC_TLS_SCHANNEL_MESSAGES)
    if (backend and info.backend == TlsBackendKind::Schannel)
    {
        const auto& native = internal.get().schannel();
        return native.messages and native.inputSize >= 5;
    }
#endif
    return false;
}

size_t TlsConnection::pendingFatalAlertSize() const
{
#if defined(SC_TLS_SCHANNEL_MESSAGES)
    if (state == TlsConnectionState::Error and backend and info.backend == TlsBackendKind::Schannel)
    {
        const auto& native = internal.get().schannel();
        if (native.messages and native.fatalAlert and native.outputOffset == 0)
            return native.outputSize;
    }
#endif
    return 0;
}

bool TlsConnection::hasPendingControl() const
{
#if SC_PLATFORM_WINDOWS
    return backend != nullptr and info.backend == TlsBackendKind::Schannel and internal.get().schannel().controlPending;
#else
    return false;
#endif
}

const TlsBackendInfo& TlsConnection::getInfo() const
{
    static const TlsBackendInfo empty;
    return backend == nullptr ? empty : info;
}
} // namespace SC

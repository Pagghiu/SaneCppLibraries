// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#pragma once
#include "TlsError.h"
#include "TlsExport.h"

#include "../Common/CompilerMove.h"
#include "../Common/OpaqueObject.h"
#include "../Common/Result.h"
#include "../Common/Span.h"
#include "../Common/StringSpan.h"

namespace SC
{
//! @addtogroup group_tls
//! @{

/// @brief TLS backend selected or requested at runtime.
enum class TlsBackendKind : uint8_t
{
    Auto,
    None,
    Schannel,
    SecureTransport,
    /// Metadata identifier for the separate TlsNetwork API; not selectable through `TlsBackend`.
    NetworkFramework,
    GnuTLS,
    OpenSSL3,
};

/// @brief TLS protocol version.
enum class TlsVersion : uint8_t
{
    Unknown,
    TLS12,
    TLS13,
};

/// @brief TLS connection state visible to callers.
enum class TlsConnectionState : uint8_t
{
    Idle,
    Handshaking,
    Connected,
    Closing,
    Closed,
    Error,
    ClosingSession,
    SessionClosed,
};

/// @brief Whether closing output preserves peer reads or intentionally terminates the whole session.
enum class TlsCloseMode : uint8_t
{
    WriteHalfClose,
    Session,
};

/// @brief Peer certificate verification policy.
enum class TlsVerifyMode : uint8_t
{
    Default,
    VerifyPeer,
    InsecureNoVerify,
};

/// @brief Windows persisted-key scope. The initial borrowed-identity path supports CurrentUser only.
enum class TlsSchannelKeyScope : uint8_t
{
    CurrentUser,
    LocalMachine,
};

/// @brief Borrowed certificate chain and private-key input.
struct SC_TLS_EXPORT TlsCertificateChain
{
    Span<const char> pemCertificateChain;
    Span<const char> pemPrivateKey;
};

/// @brief Borrowed PKCS#12 identity for Apple native servers. Windows imports are unsupported.
struct SC_TLS_EXPORT TlsPkcs12Identity
{
    Span<const char> data;
    StringSpan       password;

    /// Legacy Windows import option retained for source compatibility; Windows PKCS#12 imports are unsupported.
    TlsSchannelKeyScope schannelKeyScope = TlsSchannelKeyScope::CurrentUser;
};

/// @brief Caller-provisioned Windows software-KSP identity; SC never creates or deletes its persisted key.
/// Keep inputs immutable and the key accessible until all borrowing connections and servers have drained.
/// Only CurrentUser RSA signing keys of at least 2048 bits are supported initially.
/// Certificates are limited to 16 KiB each and four intermediates. Key names must be null-terminated UTF-16
/// and at most 255 code units, excluding the terminator.
struct SC_TLS_EXPORT TlsSchannelBorrowedIdentity
{
    Span<const char> leafCertificateDer;

    Span<const Span<const char>> intermediateCertificatesDer;

    StringSpan keyName;

    TlsSchannelKeyScope keyScope = TlsSchannelKeyScope::CurrentUser;
};

/// @brief OpenSSL server certificate chain selected for a specific client SNI server name.
///
/// GnuTLS rejects a non-empty named-certificate span until its explicit name-to-certificate mapping is implemented.
/// The server name and certificate buffers are borrowed along with the containing options span.
struct SC_TLS_EXPORT TlsServerNameCertificate
{
    StringSpan          serverName;
    TlsCertificateChain certificate;
};

/// @brief Options used when selecting a backend.
struct SC_TLS_EXPORT TlsBackendOptions
{
    TlsBackendKind backend = TlsBackendKind::Auto;
    /// Required implemented version floor for provider selection; connection options set the negotiated range.
    TlsVersion minimumVersion = TlsVersion::TLS12;

    bool requireClient = true;
    bool requireServer = false;
};

/// @brief Implemented provider features, not proof of OS policy or peer negotiation.
/// `capabilitiesOf()` describes this compiled target; `getCapabilities()` describes the initialized provider.
struct SC_TLS_EXPORT TlsBackendCapabilities
{
    bool supportsClient = false;
    bool supportsServer = false;
    bool supportsTLS12  = false;
    bool supportsTLS13  = false;
    bool supportsALPN   = false;

    bool supportsWriteHalfClose = false;
};

/// @brief Information about the selected backend and negotiated connection.
struct SC_TLS_EXPORT TlsBackendInfo
{
    TlsBackendKind backend           = TlsBackendKind::None;
    TlsVersion     negotiatedVersion = TlsVersion::Unknown;

    StringSpan backendName;
    StringSpan negotiatedProtocol;
    StringSpan applicationProtocol;
    StringSpan cipherName;
};

/// @brief Client handshake options.
///
/// Every string and span points to caller-owned memory. Keep that memory valid until the `TlsConnection` is closed.
/// The options object itself need not outlive the `startClient()` call.
struct SC_TLS_EXPORT TlsClientOptions
{
    /// Null-terminated narrow hostname (UTF-16 is rejected by implemented client adapters).
    StringSpan serverName;

    /// Inclusive range. Unknown maximum uses the minimum on Schannel, otherwise the provider ceiling.
    TlsVersion    minimumVersion = TlsVersion::TLS12;
    TlsVersion    maximumVersion = TlsVersion::Unknown;
    TlsVerifyMode verifyMode     = TlsVerifyMode::Default;

    TlsCertificateChain certificate;
    Span<StringSpan>    alpnProtocols;
    Span<const char>    caCertificates;
    /// OpenSSL/GnuTLS filesystem path must be narrow and null terminated; UTF-16 is rejected.
    StringSpan caCertificatesPath;
};

/// One borrowed identity from application configuration. Supply either a PEM
/// chain and private key, a PKCS#12 archive and optional password, or a DER
/// leaf and persisted key name with optional DER intermediates.
struct SC_TLS_EXPORT TlsServerIdentity
{
    Span<const char> certificate;
    Span<const char> privateKey;

    Span<const char> pkcs12;
    StringSpan       password;

    StringSpan keyName;

    Span<const Span<const char>> intermediates;
};

/// Only named policies permit Windows key lookup. No policy authorizes deletion.
enum class TlsPersistence : uint8_t
{
    MemoryOnly,
    ExistingOnly,
    AllowIfRequired,
};

enum class TlsProvisionPhase : uint8_t
{
    Input,
    ValidatePair,
    Lookup,
    VerifyExisting,
    Ready,
    Reconcile,
    RecordIntent,
    Create,
    Restrict,
    Import,
    Finalize,
    VerifyCreated,
    RecordCompletion,
};

enum class TlsProvisionDisposition : uint8_t
{
    NoWrite,
    VerifiedReuse,
    /// Creation outcomes are reserved for providers supporting explicit import.
    PossiblePersistence,
    CreatedUnverified,
    VerifiedCreation,
};

/// Caller-owned outcome, independent of credentials and their lifetime.
/// VerifiedReuse records a match, not permission to serve: check provision() too.
struct SC_TLS_EXPORT TlsProvisionReport
{
    TlsProvisionPhase       phase       = TlsProvisionPhase::Input;
    TlsProvisionDisposition disposition = TlsProvisionDisposition::NoWrite;

    Result primary = Result(true);
    Result cleanup = Result(true);

    /// Validated ASCII name. A nonempty provider denotes CurrentUser Software KSP.
    char       name[256] = {};
    StringSpan provider;
};

/// Windows reuse authorization from a locked, completed application journal.
/// Leave empty for unresolved enrollment. Never derive this from the incoming PEM.
struct SC_TLS_EXPORT TlsProvisionBinding
{
    StringSpan                name;       ///< Exact ASCII spelling in the journal.
    Span<const unsigned char> leafSha256; ///< 32 bytes over the leaf certificate DER.
};

struct SC_TLS_EXPORT TlsProvisionOptions
{
    /// Require a matching application key on Schannel. Memory providers still use PEM.
    static TlsProvisionOptions existingKey(StringSpan name)
    {
        TlsProvisionOptions options;
        options.name        = name;
        options.persistence = TlsPersistence::ExistingOnly;
        return options;
    }

    /// Trusted application name for named policies only. Use 1-255 ASCII letters,
    /// digits, dots, underscores or hyphens, starting with a letter or digit.
    StringSpan     name;
    TlsPersistence persistence = TlsPersistence::MemoryOnly;

    /// Optional output, replaced on each attempt. Not retained by credentials.
    TlsProvisionReport* report = nullptr;

    /// Optional for direct reuse. For managed Windows identities always pass
    /// a binding, even when empty. It is checked before lookup, never retained,
    /// and never authorizes creation. Hold the application lock through provision().
    const TlsProvisionBinding* binding = nullptr;

    /// Use the same selection as the listener. Explicit OpenSSL3 uses PEM in
    /// memory even on Windows, without resolving a named Schannel key.
    TlsBackendKind backend = TlsBackendKind::Auto;
};

/// Address-stable borrowed server configuration. Keep the immutable PEM buffers
/// and this object alive through all uses, including staged HTTPS options.
struct SC_TLS_EXPORT TlsServerCredentials
{
    TlsServerCredentials() = default;

    TlsServerCredentials(const TlsServerCredentials&)            = delete;
    TlsServerCredentials(TlsServerCredentials&&)                 = delete;
    TlsServerCredentials& operator=(const TlsServerCredentials&) = delete;
    TlsServerCredentials& operator=(TlsServerCredentials&&)      = delete;

    /// Memory backends validate the pair at startup. Windows Auto and Schannel
    /// require an existing CurrentUser key. This method never creates keys.
    [[nodiscard]] Result provision(Span<const char> chain, Span<const char> key,
                                   const TlsProvisionOptions& options = {});
    /// Discard all borrowed options and drain connections first. Never retires keys.
    [[nodiscard]] Result close();

  private:
    friend struct TlsServerOptions;
    TlsServerIdentity identity;
#if SC_PLATFORM_WINDOWS
    friend struct TlsSchannelProvision;
    friend struct TlsManagedPem;

    wchar_t          keyName[256];
    unsigned char    certificates[5][16 * 1024];
    Span<const char> intermediates[4];
#endif
};

#if defined(SC_TLS_ENABLE_MANAGED_PEM) && SC_TLS_ENABLE_MANAGED_PEM
/// Optional startup operation, separate from ordinary TLS and listener setup.
/// Serialize enrollment and preserve the application decision outside the
/// profile journal. Never repeat an uncertain enrollment or infer permission
/// from a missing file. The application owns the key through retirement.
struct SC_TLS_EXPORT TlsManagedPem
{
    enum class Admission : uint8_t
    {
        Unresolved,
        EnrollOnce,      ///< Fresh application attempt already durably spent.
        VerifyCompleted, ///< Prior success independently recorded.
    };

    StringSpan name;    ///< Reserved application name, up to 96 ASCII characters.
    StringSpan attempt; ///< Nonzero 32-digit lowercase hexadecimal identifier.
    Admission  admission = Admission::Unresolved;

    struct Outcome
    {
        TlsProvisionReport report;
        unsigned char      leafSha256[32] = {};
        bool               journalClosed  = true;
    };

    /// Call once before serving, never per connection. Only Windows Auto or
    /// Schannel uses the admission. Other supported providers borrow PEM.
    [[nodiscard]] Result prepare(TlsServerCredentials& credentials, TlsCertificateChain pem, TlsBackendKind backend,
                                 Outcome& outcome) const;
};
#endif

/// @brief Server handshake options.
///
/// Every string and span, including the `serverNameCertificates` array and its nested buffers, points to caller-owned
/// memory. Keep that memory valid until the `TlsConnection` is closed. The options object itself need not outlive the
/// `startServer()` call.
struct SC_TLS_EXPORT TlsServerOptions
{
    /// Inclusive range. Unknown maximum uses the minimum on Schannel, otherwise the provider ceiling.
    TlsVersion    minimumVersion = TlsVersion::TLS12;
    TlsVersion    maximumVersion = TlsVersion::Unknown;
    TlsVerifyMode verifyMode     = TlsVerifyMode::Default;

    TlsCertificateChain certificate;
    TlsPkcs12Identity   pkcs12Identity;

    TlsSchannelBorrowedIdentity schannelBorrowedIdentity;

    Span<StringSpan> alpnProtocols;

    Span<const char> caCertificates;
    StringSpan       caCertificatesPath;

    Span<TlsServerNameCertificate> serverNameCertificates;

    /// Replace the default identity atomically. The backend checks format and
    /// key compatibility at startup. No input is copied, converted or persisted.
    [[nodiscard]] Result setIdentity(const TlsServerIdentity& identity);
    /// Borrow prepared credentials without carrying provisioning authority.
    [[nodiscard]] Result setIdentity(TlsServerCredentials& credentials);
};

/// @brief Runtime TLS backend owner.
///
/// A backend must outlive every `TlsConnection` initialized from it. `close()` rejects the operation while any such
/// connection remains initialized; close or destroy all borrowing connections first.
struct SC_TLS_EXPORT TlsBackend
{
    TlsBackend();
    ~TlsBackend();

    TlsBackend(const TlsBackend&)            = delete;
    TlsBackend(TlsBackend&&)                 = delete;
    TlsBackend& operator=(const TlsBackend&) = delete;
    TlsBackend& operator=(TlsBackend&&)      = delete;

    [[nodiscard]] Result init(const TlsBackendOptions& options = {});
    [[nodiscard]] Result close();

    [[nodiscard]] bool isInitialized() const { return info.backend != TlsBackendKind::None; }

    [[nodiscard]] TlsBackendKind getKind() const { return info.backend; }

    [[nodiscard]] const TlsBackendInfo& getInfo() const { return info; }

    [[nodiscard]] const TlsBackendCapabilities& getCapabilities() const { return capabilities; }

    [[nodiscard]] static StringSpan nameOf(TlsBackendKind backend);

    /// @brief Reports implemented capabilities for this compiled target without probing runtime provider availability.
    [[nodiscard]] static TlsBackendCapabilities capabilitiesOf(TlsBackendKind backend);

    [[nodiscard]] static bool canSatisfy(TlsBackendKind backend, const TlsBackendOptions& options);

  private:
    friend struct TlsConnection;
    friend struct TlsConnectionPrivate;
#if defined(SC_TLS_ENABLE_TEST_HOOKS) and SC_TLS_ENABLE_TEST_HOOKS
    friend struct TlsTestHooks;
#endif

    [[nodiscard]] Result tryLoad(TlsBackendKind backend, const TlsBackendOptions& options);

    void unload();

    TlsBackendInfo         info;
    TlsBackendCapabilities capabilities;

    size_t activeConnections = 0;

    struct Internal;
    struct InternalDefinition
    {
        // Shared loader, OpenSSL and GnuTLS symbols plus native symbols only where compiled.
        static constexpr int Default = 87 * sizeof(void*);
        static constexpr int Windows = Default + 13 * sizeof(void*);
        static constexpr int Apple   = Default + 37 * sizeof(void*);
        static constexpr int Linux   = Default;

        static constexpr size_t Alignment = alignof(void*);

        using Object = Internal;
    };

  public:
    // Must be public to avoid GCC rejecting specializations that name the alias.
    using InternalOpaque = OpaqueObject<InternalDefinition>;

  private:
    InternalOpaque internal;
};

//! @}
} // namespace SC

#include "TlsConnection.h"

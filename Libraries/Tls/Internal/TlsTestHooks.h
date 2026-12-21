// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#pragma once
#include "../Tls.h"

#if SC_TLS_ENABLE_TEST_HOOKS
namespace SC
{
struct TlsTestHooks
{
    static bool     requestKeyUpdate(TlsConnection& connection, bool requestPeer);
    static size_t   pendingEncrypted(const TlsConnection& connection);
    static bool     schannelIdentityNativeCalls(const TlsBackend& backend, size_t& setups, size_t& acquisitions);
    static void     observeWrites(TlsConnection& connection, bool enabled);
    static void     readWrites(const TlsConnection& connection, size_t& calls, size_t& bytes);
    static bool     injectSecureTransportTrustFailure(TlsBackend& backend, unsigned failure);
    static bool     importedRootsWereReleased(const TlsBackend& backend);
    static unsigned secureTransportFault(const TlsBackend& backend);
    static bool     hideSecureTransportMemoryOnlyImport(TlsBackend& backend, bool hide);
    static bool     hideSymbol(TlsBackend& backend, TlsBackendKind kind, const char* symbol);
    static Result   failNextSchannelServerCredentialAcquisition(TlsBackend& backend);
#if SC_PLATFORM_WINDOWS
    static bool   schannelLeafFingerprint(TlsCertificateChain pem, unsigned char (&fingerprint)[32]);
    static Result checkSchannelPolicyOrder(TlsServerCredentials& credentials, TlsCertificateChain pem,
                                           TlsProvisionReport& report);
    struct NamedKeyScript
    {
        TlsPersistence    persistence = TlsPersistence::ExistingOnly;
        TlsProvisionPhase failure     = TlsProvisionPhase::Input;

        enum class Journal
        {
            Empty,
            Pending,
            Completed,
            Unavailable,
            Corrupt,
        };
        struct JournalStore
        {
            virtual Journal read() const      = 0;
            virtual bool    recordIntent()    = 0;
            virtual bool    completeAttempt() = 0;

          protected:
            ~JournalStore() = default;
        };

        JournalStore* store   = nullptr;
        Journal       journal = Journal::Empty;

        const TlsProvisionBinding* binding = nullptr;

        unsigned pendingAttempt     = 0;
        bool     staleCompletion    = false;
        bool     loseAcknowledgment = false;
        unsigned invalidPolicyRead  = 0;

        bool absent              = false;
        bool missingOnReopen     = false;
        bool originalMatched     = true;
        bool failSecondClose     = false;
        bool failProviderRelease = false;

        bool found      = false;
        bool readable   = true;
        bool machine    = false;
        bool extraUsage = false;
        bool exportable = false;
        bool matched    = true;
        bool released   = true;

        unsigned opens         = 0;
        unsigned closes        = 0;
        unsigned intents       = 0;
        unsigned creates       = 0;
        unsigned policyReads   = 0;
        unsigned blobs         = 0;
        unsigned finalizations = 0;
        unsigned completions   = 0;
    };
    static Result   checkSchannelPem(TlsServerCredentials& credentials, TlsCertificateChain pem, NamedKeyScript& script,
                                     TlsProvisionReport& report);
    static unsigned schannelRuntimeForVersion(uint32_t major, uint32_t build, bool serverOS);
    static unsigned schannelRuntime(const TlsBackend& backend);
    static bool     setSchannelRuntime(TlsBackend& backend, unsigned runtime);
    static bool     configureSchannelStep(TlsConnection& connection, bool server, TlsVersion version, void* script,
                                          void* initialize, void* accept, void* query, Span<const char> queuedOutput);
    static void     clearSchannelStep(TlsConnection& connection);
    static bool     configureSchannelRecords(TlsConnection& connection, void* decrypt, void* encrypt, void* apply,
                                             void* deleteContext);
    static bool     schannelControlPending(const TlsConnection& connection);
    static bool     queueSchannelOutput(TlsConnection& connection, Span<const char> data);
    static void     startSchannelInitialStep(TlsConnection& connection);
    static Span<const char> schannelInput(const TlsConnection& connection);
    static Result           checkSchannelVersionPolicy(bool enableTLS13, TlsVersion minimum, TlsVersion maximum);
    static bool             schannelProtocols(bool server, TlsVersion minimum, TlsVersion maximum, uint32_t& disabled);
    static bool             schannelFatalAlert(TlsConnection& connection, Span<char> record, char description);
    static bool             schannelInvalidControl(TlsConnection& connection, bool invalidUpdate);
    static bool             schannelRequestUpdate(TlsConnection& connection);
    static Result           advanceSchannelHandshake(TlsConnection& connection, bool postHandshake, bool& complete);
#endif
};
} // namespace SC
#endif

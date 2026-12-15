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

// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#pragma once
#include "HttpsError.h"
#include "HttpsExport.h"

#include "../Http/HttpAsyncClient.h"
#include "../Http/HttpAsyncServer.h"
#include "../Tls/TlsAsyncStreams.h"

namespace SC
{
//! @addtogroup group_https
//! @{

/// Exact-version provider used by HttpsClient and HttpsServer, independent of pump Auto selection.
inline TlsBackendKind httpsBackendForVersion(TlsVersion version, TlsBackendKind provider = TlsBackendKind::Auto)
{
    if (version != TlsVersion::TLS12 and version != TlsVersion::TLS13)
        return TlsBackendKind::None;
    if (provider != TlsBackendKind::Auto)
        return provider;
#if SC_PLATFORM_WINDOWS
    return TlsBackendKind::Schannel;
#elif SC_PLATFORM_APPLE
    return version == TlsVersion::TLS13 ? TlsBackendKind::NetworkFramework : TlsBackendKind::SecureTransport;
#else
    return TlsBackendKind::Auto;
#endif
}

/// @brief TLS policy and backend selection for an HTTPS client transport.
///
/// The client server name is derived from each `https://` URL. All pointed-to TLS option buffers must outlive
/// requests that use this transport.
struct SC_HTTPS_EXPORT HttpsClientOptions
{
    HttpsClientOptions() { tls.verifyMode = TlsVerifyMode::VerifyPeer; }

    TlsBackendOptions        backend;
    TlsAsyncTransportOptions transport;
    TlsClientOptions         tls;

    TimeMs handshakeTimeout = {30000};
};

/// @brief HTTPS adapter installed on one `HttpAsyncClient`.
///
/// The adapter preserves plain `http://` support on the attached client and upgrades only `https://` connections.
struct SC_HTTPS_EXPORT HttpsClientTransport
{
    HttpsClientTransport();
    ~HttpsClientTransport();

    HttpsClientTransport(const HttpsClientTransport&)            = delete;
    HttpsClientTransport(HttpsClientTransport&&)                 = delete;
    HttpsClientTransport& operator=(const HttpsClientTransport&) = delete;
    HttpsClientTransport& operator=(HttpsClientTransport&&)      = delete;

    /// @brief Attaches this transport to an initialized HTTP client.
    [[nodiscard]] Result init(HttpAsyncClient& client);

    /// @brief Releases TLS state and detaches this adapter after `HttpAsyncClient::close()`.
    [[nodiscard]] Result close();

    void setOptions(const HttpsClientOptions& newOptions)
    {
        options = newOptions;
        optionsGeneration++;
    }

    [[nodiscard]] const HttpsClientOptions& getOptions() const { return options; }

    [[nodiscard]] bool isActive() const { return active; }

    /// @brief Returns negotiated TLS information for the active HTTPS connection, or empty information for HTTP.
    [[nodiscard]] const TlsBackendInfo& getTlsInfo() const;

  private:
#if defined(SC_TLS_ENABLE_TEST_HOOKS) and SC_TLS_ENABLE_TEST_HOOKS
    friend struct HttpsTestHooks;
#endif

    [[nodiscard]] Result onPreflight(const HttpURLParser& url);
    [[nodiscard]] Result onSetup(HttpAsyncClientTransportSetup& setup);
    [[nodiscard]] Result onShutdown(Function<void(Result)> complete);
    [[nodiscard]] Result closeTransport();
    [[nodiscard]] Result unscheduleHandshakeTimeout();

    void rememberCloseFailure(Result result);
    void onConnected();
    void onError(Result result);
    void onHandshakeTimeout(AsyncLoopTimeout::Result& result);

    HttpAsyncClient* client = nullptr;

    TlsBackend tlsBackend;

    TlsAsyncTransport          tlsTransport;
    TlsAsyncTransportStorage<> tlsTransportStorage;

    HttpsClientOptions     options;
    Function<void(Result)> complete;
    Function<void(Result)> fail;

    AsyncLoopTimeout handshakeTimeout;
    AsyncEventLoop*  handshakeLoop = nullptr;

    Result pendingCloseResult = Result(true);

    char     serverNameStorage[256] = {0};
    uint16_t activePort             = 0;
    bool     active                 = false;
    bool     httpsOnly              = false;

    friend struct HttpsClient;

    uint64_t optionsGeneration       = 0;
    uint64_t activeOptionsGeneration = 0;
};

/// @brief Caller-provided TLS state for one accepted HTTPS server connection.
struct SC_HTTPS_EXPORT HttpsServerConnection
{
    TlsBackend                 tlsBackend;
    TlsAsyncTransport          tlsTransport;
    TlsAsyncTransportStorage<> tlsTransportStorage;

  private:
    friend struct HttpsServerTransport;

    HttpConnection*        httpConnection = nullptr;
    Function<void(Result)> complete;
    Function<void(Result)> fail;

    AsyncLoopTimeout handshakeTimeout;
    AsyncEventLoop*  handshakeLoop    = nullptr;
    bool             active           = false;
    bool             established      = false;
    bool             previousIdentity = false;
};

/// @brief TLS policy and backend selection for an HTTPS server transport.
///
/// The pointed-to certificate, key, CA, SNI, and ALPN buffers are borrowed by the validated option snapshot and must
/// remain valid and unchanged until `HttpsServerTransport::close()`.
struct SC_HTTPS_EXPORT HttpsServerOptions
{
    /// Prepare and attach a borrowed PEM identity using this listener's backend.
    /// Select the backend first. Schannel needs an explicit existing key name and policy.
    /// Keep owner and both buffers stable until all staged and active copies are discarded.
    /// Failure leaves the previous identity unchanged; do not start after an error.
    [[nodiscard]] Result setPemIdentity(TlsServerCredentials& owner, Span<const char> chain, Span<const char> key,
                                        TlsProvisionOptions provision = {});

    TlsBackendOptions        backend;
    TlsAsyncTransportOptions transport;
    TlsServerOptions         tls;

    TimeMs handshakeTimeout = {30000};
};

/// @brief HTTPS adapter installed on an `HttpAsyncServer`.
///
/// The caller supplies one `HttpsServerConnection` per `HttpConnection` passed to `HttpAsyncServer::init()`.
struct SC_HTTPS_EXPORT HttpsServerTransport
{
    HttpsServerTransport();
    ~HttpsServerTransport();

    HttpsServerTransport(const HttpsServerTransport&)            = delete;
    HttpsServerTransport(HttpsServerTransport&&)                 = delete;
    HttpsServerTransport& operator=(const HttpsServerTransport&) = delete;
    HttpsServerTransport& operator=(HttpsServerTransport&&)      = delete;

    /// @brief Validates TLS policy and identity, then attaches to a stopped server and matching TLS storage.
    [[nodiscard]] Result init(HttpAsyncServer& server, Span<HttpsServerConnection> connections);

    /// Validate and switch the active default identity on the event-loop thread.
    /// Staged options for the next init remain independent. No SNI table rotation.
    [[nodiscard]] Result replaceIdentity(TlsServerCredentials& credentials);
    [[nodiscard]] Result replaceIdentity(const TlsServerIdentity& identity);
    [[nodiscard]] bool   hasPreviousIdentityPeers() const;

    /// @brief Releases TLS state and detaches this adapter after the HTTP server has stopped.
    [[nodiscard]] Result close();

    /// @brief Stages options for the next `init()`; an attached server keeps its validated snapshot.
    void setOptions(const HttpsServerOptions& newOptions) { options = newOptions; }

    [[nodiscard]] const HttpsServerOptions& getOptions() const { return options; }

    /// @brief Returns negotiated information for this adapter's established connection, or nullptr otherwise.
    /// The view and its strings are borrowed until TLS failure, closing or slot reuse. Query only on the server loop;
    /// do not cache the pointer or its strings across these boundaries. A fresh query describes the current peer.
    /// Copy strings as well as fields to retain a snapshot. Provider-dependent fields may be empty.
    [[nodiscard]] const TlsBackendInfo* getTlsInfo(const HttpConnection& connection) const;

  private:
    [[nodiscard]] Result commitIdentity(const HttpsServerOptions& candidate);
    [[nodiscard]] Result onSetup(HttpAsyncServerTransportSetup& setup);
    [[nodiscard]] Result onReuse(HttpConnection& connection);
    [[nodiscard]] Result onShutdown(HttpConnection& connection, Function<void(Result)> complete);
    [[nodiscard]] Result closeConnection(HttpsServerConnection& connection);
    [[nodiscard]] Result unscheduleHandshakeTimeout(HttpsServerConnection& connection);

    void rememberCloseFailure(Result result);
    void onConnected(HttpsServerConnection& connection);
    void onError(HttpsServerConnection& connection, Result result);
    void onHandshakeTimeout(HttpsServerConnection& connection, AsyncLoopTimeout::Result& result);
    void onClose(HttpConnection& connection);

    [[nodiscard]] HttpsServerConnection* findConnection(HttpConnection& connection);

    HttpAsyncServer*            server = nullptr;
    Span<HttpsServerConnection> connections;
    HttpsServerOptions          options;
    HttpsServerOptions          activeOptions;

    Result pendingCloseResult = Result(true);
};

//! @}
} // namespace SC

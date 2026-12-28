// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#pragma once
#include "../Common/PlacementNew.h"
#include "../Common/TypeTraits.h"
#include "HttpsNetwork.h"

namespace SC
{
/// Fixed-capacity HTTP/1.1 listener. Keep this object, the HTTP slots and identity
/// inputs at stable addresses until close succeeds. Use one event-loop thread.
/// Fix the version at compile time to omit unused transport storage on macOS.
template <size_t Capacity, TlsVersion Minimum = TlsVersion::Unknown, TlsVersion Maximum = Minimum>
struct HttpsServer
{
    static_assert(Capacity > 0, "An HTTPS server requires at least one connection");
    static_assert((Minimum == TlsVersion::Unknown and Maximum == Minimum) or
                      (Minimum == TlsVersion::TLS12 and (Maximum == Minimum or Maximum == TlsVersion::TLS13)) or
                      (Minimum == TlsVersion::TLS13 and Maximum == Minimum),
                  "Unsupported fixed TLS version");

    HttpsServer() = default;

    HttpsServer(const HttpsServer&)            = delete;
    HttpsServer& operator=(const HttpsServer&) = delete;
    ~HttpsServer() { (void)close(); }

    using Options = HttpsServerOptions;

    /// Auto selects the native HTTPS transport. An explicit provider is never substituted.
    static Options forVersion(TlsVersion version, TlsBackendKind provider = TlsBackendKind::Auto)
    {
        HttpsServerOptions options;
        options.backend.minimumVersion = version;
        options.tls.minimumVersion     = version;
        options.tls.maximumVersion     = version;
        options.backend.backend        = httpsBackendForVersion(version, provider);
        return options;
    }

    /// Negotiate TLS 1.2 or 1.3 on one listener. Use the transport capable of
    /// the upper bound even when a peer only supports the lower bound.
    static Options forNegotiation(TlsBackendKind provider = TlsBackendKind::Auto)
    {
        auto options = forVersion(TlsVersion::TLS13, provider);

        options.backend.minimumVersion = TlsVersion::TLS12;
        options.tls.minimumVersion     = TlsVersion::TLS12;
        return options;
    }

    /// onReady may run synchronously. A failure before readiness is a listener error.
    Function<void()> onReady;

    Function<void(HttpConnection&)> onRequest;
    Function<void(Result)>          onError;

    /// A successful start requires stop, loop drain, then close. After a failed
    /// start drain the loop and close before reusing this object.
    template <typename Connection>
    [[nodiscard]] Result start(AsyncEventLoop& loop, Connection (&slots)[Capacity], StringSpan address, uint16_t port,
                               const HttpsServerOptions& options)
    {
        if (http)
            return Result::Error(HttpsResultCategory, HttpsError::ServerTransportAlreadyAttached);
        if (port == 0 or not onRequest.isValid() or not onError.isValid())
            return Result::Error(HttpsResultCategory, HttpsError::ServerInvalidConfiguration);
        if (not matchesVersion(options))
            return Result::Error(HttpsResultCategory, HttpsError::ServerInvalidConfiguration);
#if SC_PLATFORM_APPLE && defined(__BLOCKS__)
        if (networkOnly and options.backend.backend != TlsBackendKind::NetworkFramework)
            return Result::Error(HttpsResultCategory, HttpsError::ServerInvalidConfiguration);
        useNetwork = options.backend.backend == TlsBackendKind::NetworkFramework;
        if (useNetwork)
        {
            placementNew(storage.network);
            http = &storage.network.http;
        }
        else
#endif
        {
            placementNew(storage.socket);
            http = &storage.socket.http;
        }
        SC_TRY(http->init(Span<Connection>(slots)));
        http->onRequest = [this](HttpConnection& connection) { onRequest(connection); };
        http->onError   = [this](Result result) { onError(result); };
#if SC_PLATFORM_APPLE && defined(__BLOCKS__)
        if (useNetwork)
        {
            auto& network = storage.network;
            SC_TRY(network.init(loop, slots, address, options));
            network.adapter.onReady = [this](uint16_t) { announce(); };
            network.adapter.onError = [this](Result result) { onError(result); };
            SC_TRY(network.adapter.start(loop, port, network.identity));
            started = true;
            return Result(true);
        }
#endif
        auto& socket = storage.socket;
        socket.adapter.setOptions(options);
        SC_TRY(socket.adapter.init(*http, socket.connections));
        socket.adapter.setOptions({});
        SC_TRY(http->start(loop, address, port));
        started = true;
        announce();
        return Result(true);
    }

    [[nodiscard]] bool isStarted() const { return http and http->isStarted(); }
    [[nodiscard]] bool isReady() const { return ready and isStarted(); }

    /// On the loop thread, replace the identity for future TLS setups only.
    /// Keep old inputs alive until hasPreviousIdentityPeers() is false and all
    /// other borrowers are done. Failure leaves the current identity unchanged.
    [[nodiscard]] Result replaceIdentity(TlsServerCredentials& credentials)
    {
        SC_TRY(checkRotation());
        return storage.socket.adapter.replaceIdentity(credentials);
    }

    [[nodiscard]] Result replaceIdentity(const TlsServerIdentity& identity)
    {
        SC_TRY(checkRotation());
        return storage.socket.adapter.replaceIdentity(identity);
    }

    /// Tracks SC slots only, not OS handle release or permission to delete a key.
    [[nodiscard]] bool hasPreviousIdentityPeers() const
    {
#if SC_PLATFORM_APPLE && defined(__BLOCKS__)
        if (useNetwork)
            return false;
#endif
        return http and storage.socket.adapter.hasPreviousIdentityPeers();
    }

    /// Borrowed for the current peer only, as in HttpsServerTransport.
    [[nodiscard]] const TlsBackendInfo* getTlsInfo(const HttpConnection& connection) const
    {
        if (not isStarted())
            return nullptr;
#if SC_PLATFORM_APPLE && defined(__BLOCKS__)
        if (useNetwork)
            return storage.network.adapter.getTlsInfo(connection);
#endif
        return storage.socket.adapter.getTlsInfo(connection);
    }

    [[nodiscard]] Result stop()
    {
        if (not isStarted())
            return Result::Error(HttpResultCategory, HttpError::ServerNotStarted);
#if SC_PLATFORM_APPLE && defined(__BLOCKS__)
        if (useNetwork)
            return storage.network.adapter.stop();
#endif
        return http->stop();
    }

    /// Call outside callbacks after draining the loop, before destroying the server.
    [[nodiscard]] Result close()
    {
        if (not http)
            return Result(true);
        if (isStarted())
            return Result::Error(HttpsResultCategory, HttpsError::ServerTransportCloseRequiresStoppedHTTPServer);
        if (started)
        {
            SC_TRY(http->close());
            started = false;
        }
#if SC_PLATFORM_APPLE && defined(__BLOCKS__)
        if (useNetwork)
        {
            SC_TRY(storage.network.close());
            dtor(storage.network);
        }
        else
#endif
        {
            SC_TRY(storage.socket.adapter.close());
            dtor(storage.socket);
        }
        http  = nullptr;
        ready = false;
        return Result(true);
    }

  private:
    [[nodiscard]] Result checkRotation() const
    {
        if (not isReady())
            return Result::Error(HttpsResultCategory, HttpsError::ServerInvalidConfiguration);
#if SC_PLATFORM_APPLE && defined(__BLOCKS__)
        if (useNetwork)
            return Result::Error(HttpsResultCategory, HttpsError::ServerRotationUnsupported);
#endif
        return Result(true);
    }

    static bool matchesVersion(const HttpsServerOptions& options)
    {
        return Minimum == TlsVersion::Unknown or
               (options.tls.minimumVersion == Minimum and options.tls.maximumVersion == Maximum and
                options.backend.minimumVersion == Minimum);
    }

    void announce()
    {
        ready = true;
        if (onReady.isValid())
            onReady();
    }

#if SC_PLATFORM_APPLE && defined(__BLOCKS__)
    static constexpr bool networkOnly = Maximum == TlsVersion::TLS13;
#else
    static constexpr bool networkOnly = false;
#endif
    // The unused socket path gets an empty span rather than a second pool of TLS pumps.
    using SocketSlots = typename TypeTraits::Conditional<networkOnly, Span<HttpsServerConnection>,
                                                         HttpsServerConnection[Capacity]>::type;

    struct SocketSession
    {
        HttpAsyncServer      http;
        SocketSlots          connections;
        HttpsServerTransport adapter;
    };

#if SC_PLATFORM_APPLE && defined(__BLOCKS__)
    struct NetworkSession
    {
        HttpAsyncServer http;

        TlsNetworkRuntime           runtime;
        TlsNetworkIdentity          identity;
        TlsNetworkConnectionStorage scratch[Capacity];
        TlsNetworkConnection        channels[Capacity];
        TlsNetworkConnection*       pointers[Capacity];
        TlsNetworkEvent             events[16];

        TlsNetworkListener           listener;
        HttpsNetworkServerConnection mappings[Capacity];
        HttpsNetworkServerTransport  adapter;

        size_t initialized = 0;
        bool   listening   = false;

        template <typename Connection>
        Result init(AsyncEventLoop& loop, Connection (&slots)[Capacity], StringSpan address,
                    const HttpsServerOptions& options)
        {
            const auto& borrowed = options.tls.schannelBorrowedIdentity;
            if (not borrowed.leafCertificateDer.empty() or not borrowed.keyName.isEmpty() or
                not borrowed.intermediateCertificatesDer.empty() or
                options.backend.minimumVersion != options.tls.minimumVersion)
                return Result::Error(HttpsResultCategory, HttpsError::ServerInvalidConfiguration);
            SC_TRY(runtime.init());
            const auto& chain = options.tls.certificate;
            if (not chain.pemCertificateChain.empty() or not chain.pemPrivateKey.empty())
            {
                if (not options.tls.pkcs12Identity.data.empty() or not options.tls.pkcs12Identity.password.isEmpty())
                    return Result::Error(HttpsResultCategory, HttpsError::ServerInvalidConfiguration);
                SC_TRY(identity.initPem(runtime, chain));
            }
            else
            {
                SC_TRY(identity.init(runtime, options.tls.pkcs12Identity));
            }
            for (; initialized < Capacity; ++initialized)
            {
                const size_t i = initialized;
                SC_TRY(scratch[i].init(channels[i], runtime, loop, slots[i].buffersPool));
                pointers[i] = &channels[i];
                mappings[i].setStorage(slots[i], channels[i]);
            }
            SC_TRY(listener.init(runtime, loop, pointers, events));
            listening = true;
            HttpsNetworkServerOptions policy;
            policy.address            = address;
            policy.handshakeTimeout   = options.handshakeTimeout;
            policy.tls                = options.tls;
            policy.tls.pkcs12Identity = {};
            policy.tls.certificate    = {};
            adapter.setOptions(policy);
            return adapter.init(http, listener, mappings);
        }

        Result close()
        {
            if (listening)
            {
                SC_TRY(listener.close());
                SC_TRY(adapter.close());
                SC_TRY(listener.shutdown());
                listening = false;
            }
            while (initialized)
            {
                SC_TRY(channels[initialized - 1].shutdown());
                --initialized;
            }
            if (identity.isInitialized())
            {
                SC_TRY(identity.close());
            }
            return runtime.isInitialized() ? runtime.close() : Result(true);
        }
    };
    bool useNetwork = false;
#endif

    // Both adapters borrow the same HTTP slots; only the selected one can own a listener.
    union Storage
    {
        Storage() {}
        ~Storage() {}
        SocketSession socket;
#if SC_PLATFORM_APPLE && defined(__BLOCKS__)
        NetworkSession network;
#endif
    } storage;

    HttpAsyncServer* http = nullptr;

    bool started = false;
    bool ready   = false;
};

/// Fixed negotiation range. Uses only Network.framework storage on Apple with blocks.
template <size_t Capacity>
using HttpsNegotiatingServer = HttpsServer<Capacity, TlsVersion::TLS12, TlsVersion::TLS13>;
} // namespace SC

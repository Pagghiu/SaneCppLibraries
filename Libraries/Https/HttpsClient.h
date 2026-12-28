// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#pragma once
#include "../Common/PlacementNew.h"
#include "HttpsNetwork.h"

namespace SC
{
/// One HTTPS-only HTTP/1.1 client. Keep the loop, buffers and option inputs
/// alive until stop(), loop drain and close() have succeeded.
struct HttpsClient : private HttpAsyncClient
{
    using HttpAsyncClient::getResponse;
    using HttpAsyncClient::Header;
    using HttpAsyncClient::onError;
    using HttpAsyncClient::onPrepareRequest;
    using HttpAsyncClient::onResponse;
    using HttpAsyncClient::RequestOptions;

    struct Options
    {
        Options() { tls.verifyMode = TlsVerifyMode::VerifyPeer; }

        TlsClientOptions tls;
        TlsBackendKind   backend = TlsBackendKind::Auto;

        TimeMs handshakeTimeout = {30000};

        /// Network.framework only. Changes routing, never the URL verification name.
        StringSpan endpointHost;
    };

    /// Auto selects the native HTTPS transport. An explicit provider is never substituted.
    static Options forVersion(TlsVersion version, TlsBackendKind provider = TlsBackendKind::Auto)
    {
        Options options;
        options.tls.minimumVersion = version;
        options.tls.maximumVersion = version;
        options.backend            = httpsBackendForVersion(version, provider);
        return options;
    }

    HttpsClient()                              = default;
    HttpsClient(const HttpsClient&)            = delete;
    HttpsClient& operator=(const HttpsClient&) = delete;
    ~HttpsClient() { (void)close(); }

    [[nodiscard]] Result init(AsyncEventLoop& loop, HttpConnectionBase& httpStorage, const Options& options)
    {
        if (eventLoop or options.backend == TlsBackendKind::None)
            return invalid();
        const bool network = options.backend == TlsBackendKind::NetworkFramework;
        if (network and
            (options.tls.minimumVersion != TlsVersion::TLS13 or options.tls.maximumVersion != TlsVersion::TLS13))
            return invalid();
        if (not network and not options.endpointHost.isEmpty())
            return invalid();
#if !SC_PLATFORM_APPLE || !defined(__BLOCKS__)
        if (network)
            return invalid();
#endif
        SC_TRY(HttpAsyncClient::init(httpStorage));
        eventLoop = &loop;
        Result result(true);
#if SC_PLATFORM_APPLE && defined(__BLOCKS__)
        useNetwork = network;
        if (network)
        {
            placementNew(storage.network);
            result = storage.network.init(*this, loop, httpStorage, options);
        }
        else
#endif
        {
            placementNew(storage.socket);
            HttpsClientOptions policy;
            policy.backend.backend        = options.backend;
            policy.backend.minimumVersion = options.tls.minimumVersion;
            policy.tls                    = options.tls;
            policy.handshakeTimeout       = options.handshakeTimeout;
            storage.socket.setOptions(policy);
            storage.socket.httpsOnly = true;
            result                   = storage.socket.init(*this);
        }
        if (not result)
            (void)close();
        return result;
    }

    [[nodiscard]] Result get(StringSpan url, bool keepAlive = false)
    {
        return eventLoop and not stopped ? HttpAsyncClient::get(*eventLoop, url, keepAlive) : invalid();
    }

    [[nodiscard]] Result sendRequest(const RequestOptions& options)
    {
        return eventLoop and not stopped ? HttpAsyncClient::sendRequest(*eventLoop, options) : invalid();
    }

    [[nodiscard]] const TlsBackendInfo& getTlsInfo() const
    {
        static const TlsBackendInfo empty = {};
        if (not eventLoop)
            return empty;
#if SC_PLATFORM_APPLE && defined(__BLOCKS__)
        if (useNetwork)
            return storage.network.adapter.getTlsInfo();
#endif
        return storage.socket.getTlsInfo();
    }

    /// May be called from callbacks. Drain the loop before releasing storage.
    [[nodiscard]] Result stop()
    {
        if (not eventLoop or stopped)
            return Result(true);
        stopped = true;
        return HttpAsyncClient::close();
    }

    /// Call outside callbacks. If cancellation is pending drain the loop and retry.
    [[nodiscard]] Result close()
    {
        if (not eventLoop)
            return Result(true);
        // A stop from the response callback can precede HTTP's final state
        // transition. Reset it again outside callbacks before releasing ownership.
        stopped = true;
        SC_TRY(HttpAsyncClient::close());
#if SC_PLATFORM_APPLE && defined(__BLOCKS__)
        if (useNetwork)
        {
            SC_TRY(storage.network.close());
            dtor(storage.network);
        }
        else
#endif
        {
            SC_TRY(storage.socket.close());
            dtor(storage.socket);
        }
        eventLoop = nullptr;
        stopped   = false;
        return Result(true);
    }

  private:
    static Result invalid() { return Result::Error(HttpsResultCategory, HttpsError::ClientInvalidConfiguration); }

#if SC_PLATFORM_APPLE && defined(__BLOCKS__)
    struct NetworkSession
    {
        TlsNetworkRuntime           runtime;
        TlsNetworkConnectionStorage scratch;
        TlsNetworkConnection        channel;
        HttpsNetworkClientTransport adapter;

        bool initialized = false;

        Result init(HttpAsyncClient& client, AsyncEventLoop& loop, HttpConnectionBase& connection,
                    const Options& options)
        {
            SC_TRY(runtime.init());
            SC_TRY(scratch.init(channel, runtime, loop, connection.buffersPool));
            initialized = true;
            HttpsNetworkClientOptions policy;
            policy.endpointHost     = options.endpointHost;
            policy.tls              = options.tls;
            policy.handshakeTimeout = options.handshakeTimeout;
            adapter.setOptions(policy);
            return adapter.init(client, channel);
        }

        Result close()
        {
            SC_TRY(adapter.close());
            if (initialized)
            {
                SC_TRY(channel.shutdown());
                initialized = false;
            }
            return runtime.isInitialized() ? runtime.close() : Result(true);
        }
    };
    bool useNetwork = false;
#endif

    union Storage
    {
        Storage() {}
        ~Storage() {}
        HttpsClientTransport socket;
#if SC_PLATFORM_APPLE && defined(__BLOCKS__)
        NetworkSession network;
#endif
    } storage;

    AsyncEventLoop* eventLoop = nullptr;
    bool            stopped   = false;
};
} // namespace SC

// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#include "SaneCppHttps.h"

namespace
{
struct ConsumePublicHttpsHeaderSymbols
{
    ConsumePublicHttpsHeaderSymbols()
    {
        SC::HttpsClientOptions    clientOptions;
        SC::HttpsClientTransport  clientTransport;
        SC::HttpsServerOptions    serverOptions;
        SC::HttpsServerConnection serverConnection;
        SC::HttpsServerTransport  serverTransport;

        clientOptions.backend.backend = SC::TlsBackendKind::Auto;
        serverOptions.backend.backend = SC::TlsBackendKind::Auto;

        (void)clientOptions;
        (void)clientTransport;
        (void)serverOptions;
        (void)serverConnection;
        (void)serverTransport;
#if SC_PLATFORM_APPLE && defined(__BLOCKS__)
        SC::HttpsNetworkClientTransport networkClient;
        SC::HttpsNetworkServerTransport networkServer;
        SC::HttpsNetworkServerOptions   networkOptions;
        networkOptions.tls.minimumVersion = SC::TlsVersion::TLS13;
        networkServer.setOptions(networkOptions);
#endif
    }
} consumePublicHttpsHeaderSymbols;
} // namespace

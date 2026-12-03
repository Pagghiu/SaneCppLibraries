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
    }
} consumePublicHttpsHeaderSymbols;
} // namespace

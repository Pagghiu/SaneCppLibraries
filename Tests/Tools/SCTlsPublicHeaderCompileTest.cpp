// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#include "SaneCppTls.h"

namespace
{
struct ConsumePublicTlsHeaderSymbols
{
    ConsumePublicTlsHeaderSymbols()
    {
        SC::TlsBackendOptions backendOptions;
        SC::TlsClientOptions  clientOptions;
        SC::TlsServerOptions  serverOptions;

        backendOptions.backend = SC::TlsBackendKind::Auto;

        (void)backendOptions;
        (void)clientOptions;
        (void)serverOptions;
#if SC_PLATFORM_APPLE && defined(__BLOCKS__)
        SC::TlsNetworkRuntime    runtime;
        SC::TlsNetworkConnection connection;
        SC::TlsNetworkListener   listener;
        SC::TlsNetworkIdentity   identity;
        static_assert(sizeof(SC::TlsNetworkConnectionStorage) > 0, "Connection scratch must be public");
#endif
    }
} consumePublicTlsHeaderSymbols;
} // namespace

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
    }
} consumePublicTlsHeaderSymbols;
} // namespace

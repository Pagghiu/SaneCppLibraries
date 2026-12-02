// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#pragma once
#include "Libraries/Tls/Tls.h"
#include "Libraries/Tls/TlsError.h"

#if SC_PLATFORM_WINDOWS || SC_PLATFORM_APPLE
static SC::Result expectNativeTlsServerAvailability(bool& available)
{
    available = false;
    SC::TlsBackendOptions options;
#if SC_PLATFORM_WINDOWS
    options.backend = SC::TlsBackendKind::Schannel;
#else
    options.backend = SC::TlsBackendKind::SecureTransport;
#endif
    options.requireServer = true;
    SC::TlsBackend   server;
    const SC::Result result = server.init(options);
    if (result)
    {
        SC_TRY(SC::Result::Explicit(server.getCapabilities().supportsServer));
        SC_TRY(server.close());
        available = true;
        return SC::Result(true);
    }
#if SC_PLATFORM_APPLE
    SC_TRY(result.isError(SC::TlsResultCategory, SC::TlsError::BackendSecureTransportMemoryPKCS12ImportUnavailable)
               ? SC::Result(true)
               : result);
    SC_TRY(SC::Result::Explicit(not server.isInitialized()));
    options.requireServer = false;
    SC::TlsBackend client;
    SC_TRY(client.init(options));
    SC_TRY(
        SC::Result::Explicit(client.getCapabilities().supportsClient and not client.getCapabilities().supportsServer));
    return client.close();
#else
    return result;
#endif
}
#endif

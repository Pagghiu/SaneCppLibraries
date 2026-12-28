// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#define SANE_CPP_IMPLEMENTATION
#include "SaneCppTlsStandalone.h"

int main()
{
    using namespace SC;
    TlsBackendOptions options;
    options.requireClient = true;
    TlsBackend    backend;
    TlsConnection session;
    if (not backend.init(options) or not session.init(backend))
        return 1;
    if (not backend.close().isError(TlsResultCategory, TlsError::BackendActiveConnectionsClosedFirst))
        return 2;

    TlsClientOptions client;
    client.serverName = "localhost";
    char   flight[16384];
    size_t produced = 0;
    if (not session.startClient(client) or not session.produceEncrypted(flight, produced))
        return 3;
    // Handshake record followed by ClientHello, without contacting a server.
    if (produced < 6 or flight[0] != 22 or flight[5] != 1)
        return 4;
    return session.close() and backend.close() ? 0 : 5;
}

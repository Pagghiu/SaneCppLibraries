// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#pragma once
#include "Tls.h"

#if SC_PLATFORM_APPLE && defined(__BLOCKS__)
#include "Internal/TlsNetworkListener.h"

namespace SC
{
/// Caller-owned scratch for one connection. Keep at a fixed address until shutdown.
struct TlsNetworkConnectionStorage
{
    TlsNetworkEvent              events[16];
    AsyncReadableStream::Request reads[4];
    AsyncWritableStream::Request writes[4];

    [[nodiscard]] Result init(TlsNetworkConnection& connection, TlsNetworkRuntime& runtime, AsyncEventLoop& loop,
                              AsyncBuffersPool& buffers)
    {
        return connection.init(runtime, loop, buffers, events, reads, writes);
    }
};
} // namespace SC
#endif

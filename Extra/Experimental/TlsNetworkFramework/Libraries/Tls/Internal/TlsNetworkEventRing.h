// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#pragma once
#include "TlsNetworkError.h"

#include "Libraries/Tls/TlsExport.h"

#include "Libraries/Common/Result.h"
#include "Libraries/Common/Span.h"

namespace SC
{
enum class TlsNetworkEventType : uint8_t
{
    None,
    ListenerState,
    AcceptedConnection,
    ConnectionState,
    ReceivedData,
    SendComplete,
    TrustResult,
};

struct TlsNetworkEvent
{
    TlsNetworkEventType type = TlsNetworkEventType::None;

    void* object  = nullptr;
    void* payload = nullptr;

    int32_t state     = 0;
    int32_t errorCode = 0;

    uint16_t tlsVersion = 0;
    uint16_t port       = 0;

    char applicationProtocol[256] = {};

    bool complete = false;
    bool final    = false;
};

/// Internal single-producer/single-consumer queue between Dispatch and the SC event loop.
struct SC_TLS_EXPORT TlsNetworkEventRing
{
    [[nodiscard]] Result init(Span<TlsNetworkEvent> storage);
    [[nodiscard]] Result reset();

    [[nodiscard]] bool push(const TlsNetworkEvent& event);
    [[nodiscard]] bool pop(TlsNetworkEvent& event);

    [[nodiscard]] bool   isEmpty() const;
    [[nodiscard]] bool   hasOverflowed() const;
    [[nodiscard]] size_t capacity() const { return events.sizeInElements() - 1; }

  private:
    [[nodiscard]] int32_t loadProducerRelaxed() const;
    [[nodiscard]] int32_t loadProducerAcquire() const;
    [[nodiscard]] int32_t loadConsumerRelaxed() const;
    [[nodiscard]] int32_t loadConsumerAcquire() const;
    void                  storeProducerRelease(int32_t value);
    void                  storeConsumerRelease(int32_t value);

    Span<TlsNetworkEvent> events;

    int32_t producer = 0;
    int32_t consumer = 0;
    int32_t overflow = 0;
};
} // namespace SC

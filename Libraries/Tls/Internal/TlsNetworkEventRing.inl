// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT

namespace SC
{
Result TlsNetworkEventRing::init(Span<TlsNetworkEvent> storage)
{
#if !SC_PLATFORM_APPLE
    (void)storage;
    return Result::Error(TlsResultCategory, TlsNetworkError::NetworkEventRingNetworkFrameworkAvailableApplePlatforms);
#else
    SC_TRY((events.empty()) ? Result(true)
                            : Result::Error(TlsResultCategory, TlsNetworkError::NetworkEventRingAlreadyInitialized));
    SC_TRY((storage.sizeInElements() >= 2)
               ? Result(true)
               : Result::Error(TlsResultCategory, TlsNetworkError::NetworkEventRingStorageNeedsAtLeastTwoEvents));
    events   = storage;
    producer = 0;
    consumer = 0;
    overflow = 0;
    return Result(true);
#endif
}

Result TlsNetworkEventRing::reset()
{
    SC_TRY((not events.empty()) ? Result(true)
                                : Result::Error(TlsResultCategory, TlsNetworkError::NetworkEventRingNotInitialized));
    SC_TRY((isEmpty())
               ? Result(true)
               : Result::Error(TlsResultCategory, TlsNetworkError::NetworkEventRingCannotResetWithQueuedEvents));
    producer = 0;
    consumer = 0;
#if SC_PLATFORM_WINDOWS
    overflow = 0;
#else
    __atomic_store_n(&overflow, 0, __ATOMIC_RELEASE);
#endif
    return Result(true);
}

bool TlsNetworkEventRing::push(const TlsNetworkEvent& event)
{
    const size_t  write = static_cast<size_t>(loadProducerRelaxed());
    const int32_t next  = static_cast<int32_t>((write + 1) % events.sizeInElements());
    const auto    read  = loadConsumerAcquire();
    // Shed excess accepts without losing the failed/cancelled notifications
    // needed to retire this listener. Only the serial producer writes here.
    if (event.type == TlsNetworkEventType::AcceptedConnection)
    {
        const auto count     = events.sizeInElements();
        const auto available = (static_cast<size_t>(read) + count - write - 1) % count;
        if (available <= 2)
            return false;
    }
    if (next == read)
    {
#if SC_PLATFORM_WINDOWS
        overflow = 1;
#else
        __atomic_store_n(&overflow, 1, __ATOMIC_RELEASE);
#endif
        return false;
    }
    events[write] = event;
    storeProducerRelease(next);
    return true;
}

bool TlsNetworkEventRing::pop(TlsNetworkEvent& event)
{
    const int32_t read = loadConsumerRelaxed();
    if (read == loadProducerAcquire())
    {
        return false;
    }
    event = events[static_cast<size_t>(read)];
    storeConsumerRelease(static_cast<int32_t>((static_cast<size_t>(read) + 1) % events.sizeInElements()));
    return true;
}

bool TlsNetworkEventRing::isEmpty() const { return loadConsumerRelaxed() == loadProducerAcquire(); }

bool TlsNetworkEventRing::hasOverflowed() const
{
#if SC_PLATFORM_WINDOWS
    return overflow != 0;
#else
    return __atomic_load_n(&overflow, __ATOMIC_ACQUIRE) != 0;
#endif
}

int32_t TlsNetworkEventRing::loadProducerRelaxed() const
{
#if SC_PLATFORM_WINDOWS
    return producer;
#else
    return __atomic_load_n(&producer, __ATOMIC_RELAXED);
#endif
}

int32_t TlsNetworkEventRing::loadProducerAcquire() const
{
#if SC_PLATFORM_WINDOWS
    return producer;
#else
    return __atomic_load_n(&producer, __ATOMIC_ACQUIRE);
#endif
}

int32_t TlsNetworkEventRing::loadConsumerRelaxed() const
{
#if SC_PLATFORM_WINDOWS
    return consumer;
#else
    return __atomic_load_n(&consumer, __ATOMIC_RELAXED);
#endif
}

int32_t TlsNetworkEventRing::loadConsumerAcquire() const
{
#if SC_PLATFORM_WINDOWS
    return consumer;
#else
    return __atomic_load_n(&consumer, __ATOMIC_ACQUIRE);
#endif
}

void TlsNetworkEventRing::storeProducerRelease(int32_t value)
{
#if SC_PLATFORM_WINDOWS
    producer = value;
#else
    __atomic_store_n(&producer, value, __ATOMIC_RELEASE);
#endif
}

void TlsNetworkEventRing::storeConsumerRelease(int32_t value)
{
#if SC_PLATFORM_WINDOWS
    consumer = value;
#else
    __atomic_store_n(&consumer, value, __ATOMIC_RELEASE);
#endif
}
} // namespace SC

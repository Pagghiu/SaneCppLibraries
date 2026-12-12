// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#pragma once
#include "TlsNetworkError.h"

#include "TlsNetworkConnection.h"
#include "TlsNetworkIdentity.h"

namespace SC
{
/// Network.framework TLS listener assigning accepted peers to caller-owned connection slots.
struct SC_TLS_EXPORT TlsNetworkListener
{
    enum class State : uint8_t
    {
        Idle,
        Starting,
        Ready,
        Cancelling,
        Terminal,
    };

    TlsNetworkListener();
    ~TlsNetworkListener();

    TlsNetworkListener(const TlsNetworkListener&)            = delete;
    TlsNetworkListener(TlsNetworkListener&&)                 = delete;
    TlsNetworkListener& operator=(const TlsNetworkListener&) = delete;
    TlsNetworkListener& operator=(TlsNetworkListener&&)      = delete;

    [[nodiscard]] Result init(TlsNetworkRuntime& runtime, AsyncEventLoop& eventLoop,
                              Span<TlsNetworkConnection*> connectionSlots, Span<TlsNetworkEvent> eventStorage);
    [[nodiscard]] Result claimTransport(const void* owner);
    [[nodiscard]] Result releaseTransport(const void* owner);
    [[nodiscard]] bool   matches(const AsyncEventLoop& eventLoop) const { return loop == &eventLoop; }
    [[nodiscard]] bool   matchesSlot(size_t index, const TlsNetworkConnection& connection,
                                     const AsyncBuffersPool& pool) const;
    [[nodiscard]] size_t capacity() const { return slots.sizeInElements(); }
    /// Bind one numeric address. Port zero requests an ephemeral port reported by onReady.
    [[nodiscard]] Result start(uint16_t port, TlsNetworkIdentity& identity, const TlsServerOptions& options,
                               StringSpan address = "127.0.0.1", const void* owner = nullptr);
    [[nodiscard]] Result cancel();
    [[nodiscard]] Result close();
    [[nodiscard]] Result shutdown();

    [[nodiscard]] State    getState() const { return state; }
    [[nodiscard]] uint16_t getPort() const { return boundPort; }
    [[nodiscard]] bool     canClose() const;

    Function<void(uint16_t)>              onReady;
    Function<void(TlsNetworkConnection&)> onAccepted;
    Function<void(Result)>                onError;
    Function<void()>                      onClosed;

  private:
    void                 enqueue(const TlsNetworkEvent& event);
    void                 onWakeUp(AsyncLoopWakeUp::Result& result);
    void                 processEvent(const TlsNetworkEvent& event);
    void                 processAccepted(void* retainedNativeConnection);
    void                 reportError(TlsNetworkError error);
    [[nodiscard]] Result resetAfterClose();

    TlsNetworkRuntime* runtime = nullptr;
    AsyncEventLoop*    loop    = nullptr;

    const void*                 transportOwner = nullptr;
    Span<TlsNetworkConnection*> slots;
    TlsNetworkEventRing         ring;
    AsyncLoopWakeUp             wakeUp;

    void* dispatchQueue  = nullptr;
    void* nativeListener = nullptr;

    State    state     = State::Idle;
    uint16_t boundPort = 0;

    bool nativeTerminal  = false;
    bool errorReported   = false;
    bool barrierComplete = false;
};
} // namespace SC

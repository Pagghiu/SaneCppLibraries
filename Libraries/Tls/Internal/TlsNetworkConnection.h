// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#pragma once
#include "TlsNetworkError.h"

#include "TlsNetworkEventRing.h"
#include "TlsNetworkRuntime.h"

#include "../../Async/Async.h"
#include "../../AsyncStreams/AsyncStreams.h"
#include "../../Tls/Tls.h"

namespace SC
{
struct TlsNetworkConnection;
struct TlsNetworkListener;

struct SC_TLS_EXPORT TlsNetworkReadableStream : public AsyncReadableStream
{
  protected:
    friend struct TlsNetworkConnection;

    Result asyncRead() override;
    Result asyncDestroyReadable() override;

  private:
    TlsNetworkConnection* connection = nullptr;
};

struct SC_TLS_EXPORT TlsNetworkWritableStream : public AsyncWritableStream
{
  protected:
    friend struct TlsNetworkConnection;

    Result asyncWrite(AsyncBufferView::ID bufferID, Function<void(AsyncBufferView::ID)> callback) override;
    bool   canEndWritable() override;
    Result asyncDestroyWritable() override;

  private:
    TlsNetworkConnection* connection = nullptr;
};

/// Network.framework connection with plaintext streams and caller-owned callback storage.
struct SC_TLS_EXPORT TlsNetworkConnection
{
    enum class State : uint8_t
    {
        Idle,
        Starting,
        Ready,
        Cancelling,
        Terminal,
    };

    TlsNetworkConnection();
    ~TlsNetworkConnection();

    TlsNetworkConnection(const TlsNetworkConnection&)            = delete;
    TlsNetworkConnection(TlsNetworkConnection&&)                 = delete;
    TlsNetworkConnection& operator=(const TlsNetworkConnection&) = delete;
    TlsNetworkConnection& operator=(TlsNetworkConnection&&)      = delete;

    [[nodiscard]] Result init(TlsNetworkRuntime& runtime, AsyncEventLoop& eventLoop, AsyncBuffersPool& buffersPool,
                              Span<TlsNetworkEvent> eventStorage, Span<AsyncReadableStream::Request> readableRequests,
                              Span<AsyncWritableStream::Request> writableRequests);
    /// An adapter may reserve the connection across requests until releaseTransport.
    [[nodiscard]] Result claimTransport(const void* owner);
    [[nodiscard]] Result releaseTransport(const void* owner);
    [[nodiscard]] bool   matches(const AsyncEventLoop& eventLoop, const AsyncBuffersPool& pool) const
    {
        return loop == &eventLoop and buffers == &pool;
    }
    [[nodiscard]] Result startClient(StringSpan endpointHost, uint16_t port, const TlsClientOptions& options,
                                     const void* owner = nullptr);
    [[nodiscard]] Result restartWritable();
    /// Queues the final plaintext buffer, then cancels locally after native send acknowledgement so the peer sees EOF.
    /// This closes the whole connection; Network.framework TLS half-close is not supported.
    [[nodiscard]] Result finishWritesAndClose(AsyncBufferView::ID                 bufferID,
                                              Function<void(AsyncBufferView::ID)> callback = {});
    [[nodiscard]] Result cancel();
    [[nodiscard]] Result close();
    [[nodiscard]] Result shutdown();

    [[nodiscard]] State                 getState() const { return state; }
    [[nodiscard]] bool                  canClose() const;
    [[nodiscard]] const TlsBackendInfo& getInfo() const { return info; }

    TlsNetworkReadableStream& readable() { return readableStream; }
    TlsNetworkWritableStream& writable() { return writableStream; }

    Function<void()>       onReady;
    Function<void(Result)> onError;
    Function<void()>       onClosed;

  private:
    friend struct TlsNetworkConnectionTestAccess;
    friend struct TlsNetworkReadableStream;
    friend struct TlsNetworkListener;
    friend struct TlsNetworkWritableStream;
    [[nodiscard]] Result startAccepted(void* retainedNativeConnection);

    [[nodiscard]] Result startRead();
    [[nodiscard]] Result startWrite(AsyncBufferView::ID bufferID, Function<void(AsyncBufferView::ID)>&& callback);
    [[nodiscard]] bool   endWritable();
    [[nodiscard]] Result beginStreamDestroy(bool readable);
    void                 enqueue(const TlsNetworkEvent& event);
    void                 onWakeUp(AsyncLoopWakeUp::Result& result);
    void                 processEvent(const TlsNetworkEvent& event);
    void                 processReceived(const TlsNetworkEvent& event);
    void                 maybeFinishBarrier();
    void                 reportError(TlsNetworkError error);
    void                 releaseEventPayload(const TlsNetworkEvent& event);
    void                 copyMetadata(TlsNetworkEvent& event) const;
    [[nodiscard]] Result startNativeConnection();
    [[nodiscard]] Result createCustomAnchors(Span<const char> pemCertificate);
    [[nodiscard]] Result resetAfterClose();

    TlsNetworkRuntime* runtime        = nullptr;
    const void*        transportOwner = nullptr;
    AsyncEventLoop*    loop           = nullptr;
    AsyncBuffersPool*  buffers        = nullptr;

    TlsNetworkEventRing ring;
    AsyncLoopWakeUp     wakeUp;

    TlsNetworkReadableStream readableStream;
    TlsNetworkWritableStream writableStream;

    void* dispatchQueue    = nullptr;
    void* nativeConnection = nullptr;
    void* customAnchors    = nullptr;

    AsyncBufferView::ID readBufferID;
    Span<char>          readBuffer;

    AsyncBufferView::ID                 writeBufferID;
    AsyncBufferView::ID                 finalBufferID;
    Function<void(AsyncBufferView::ID)> writeCallback;

    TlsBackendInfo info;
    char           applicationProtocol[256] = {};

    State state = State::Idle;

    bool readInFlight    = false;
    bool writeInFlight   = false;
    bool finalInFlight   = false;
    bool finalRequested  = false;
    bool finalComplete   = false;
    bool nativeTerminal  = false;
    bool readableDestroy = false;
    bool writableDestroy = false;
    bool errorReported   = false;
    bool barrierComplete = false;
};
} // namespace SC

// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#pragma once
#include "TlsConnection.h"

#include "../AsyncStreams/AsyncStreams.h"

namespace SC
{
struct TlsAsyncTransport;
//! @addtogroup group_tls
//! @{

/// @brief Drives a TLS client or server handshake between encrypted async streams.
///
/// The pump attaches to an encrypted readable stream and writable stream. Incoming encrypted bytes are consumed by the
/// wrapped `TlsConnection`; generated encrypted handshake bytes are written to the encrypted writable stream. Once the
/// connection reaches `TlsConnectionState::Connected`, `onConnected` is invoked.
struct SC_TLS_EXPORT TlsAsyncHandshakePump
{
    TlsAsyncHandshakePump();
    ~TlsAsyncHandshakePump();

    TlsAsyncHandshakePump(const TlsAsyncHandshakePump&)            = delete;
    TlsAsyncHandshakePump(TlsAsyncHandshakePump&&)                 = delete;
    TlsAsyncHandshakePump& operator=(const TlsAsyncHandshakePump&) = delete;
    TlsAsyncHandshakePump& operator=(TlsAsyncHandshakePump&&)      = delete;

    [[nodiscard]] Result init(TlsConnection& tlsConnection, AsyncReadableStream& encryptedReadable,
                              AsyncWritableStream& encryptedWritable);
    [[nodiscard]] Result close();

    [[nodiscard]] Result startClient(const TlsClientOptions& clientOptions);
    [[nodiscard]] Result startServer(const TlsServerOptions& serverOptions);

    /// True only after the handshake flight has drained to the encrypted writable.
    [[nodiscard]] bool isConnected() const;

    Function<void()>       onConnected;
    Function<void(Result)> onError;

  private:
    TlsConnection*       connection = nullptr;
    AsyncReadableStream* readable   = nullptr;
    AsyncWritableStream* writable   = nullptr;

    friend struct TlsAsyncTransport;
    AsyncBufferView::ID pendingOutputBufferID;
    bool                inputEnded = false;

    bool   alertInFlight = false;
    void   finishAlert();
    Result alertError        = Result(true);
    bool   connectedEmitted  = false;
    bool   drainingEncrypted = false;
    bool   drainRequested    = false;
    bool   outputInFlight    = false;
    bool   closing           = false;

    [[nodiscard]] Result updateListeners(bool adding);
    [[nodiscard]] Result startReading();
    [[nodiscard]] Result consumeEncrypted(Span<const char> data);
    [[nodiscard]] Result drainEncrypted();
    [[nodiscard]] Result writePendingOutput();

    [[nodiscard]] bool providerConnected() const;
    void               maybeEmitConnected();
    void               fail(Result result);

    void onEncryptedData(AsyncBufferView::ID bufferID);
    void onEncryptedWritableError(Result result);
    void onEncryptedWritableDrain();
    void onEncryptedReadableEnd();
};

/// @brief AsyncStreams adapter that turns plaintext writes into encrypted TLS records.
///
/// The wrapped `TlsConnection` must already be initialized and handshaken. Callers can use this transform between an
/// application plaintext producer and an encrypted transport writable stream.
struct SC_TLS_EXPORT TlsAsyncEncryptStream : public AsyncDuplexStream
{
    TlsAsyncEncryptStream();

    [[nodiscard]] Result init(AsyncBuffersPool& buffersPool, TlsConnection& tlsConnection,
                              Span<AsyncReadableStream::Request> readableRequests,
                              Span<AsyncWritableStream::Request> writableRequests, bool sendClosingAlert = true);

    [[nodiscard]] Result setSendCloseNotifyOnEnd(bool enabled, TlsCloseMode mode = TlsCloseMode::WriteHalfClose);

    [[nodiscard]] bool getSendCloseNotifyOnEnd() const { return sendCloseNotifyOnEnd; }

  private:
    friend struct TlsAsyncTransport;

    TlsConnection*     connection = nullptr;
    TlsAsyncTransport* owner      = nullptr;

    size_t consumedInputBytes = 0;

    TlsCloseMode closeMode = TlsCloseMode::WriteHalfClose;

    bool sendCloseNotifyOnEnd = true;
    bool closeNotifyComplete  = false;
    bool readableEnded        = false;
    bool drainingEncrypted    = false;
    bool drainRequested       = false;
    bool outputBlocked        = false;
    bool controlBlocked       = false;
    bool writerDeferred       = false;

    [[nodiscard]] Result drainEncrypted(bool& madeProgress, bool& blocked, bool readDriven);

    void resumeAfterEncryptedWrite();
    void pushReadableEndOnce();

    virtual Result asyncRead() override;
    virtual Result asyncWrite(AsyncBufferView::ID bufferID, Function<void(AsyncBufferView::ID)> cb) override;
    virtual bool   canEndWritable() override;
};

/// @brief AsyncStreams adapter that turns encrypted TLS records into plaintext bytes.
///
/// The wrapped `TlsConnection` must already be initialized. Feeding encrypted handshake or record bytes through this
/// stream advances the TLS pump and emits any available plaintext.
struct SC_TLS_EXPORT TlsAsyncDecryptStream : public AsyncDuplexStream
{
    TlsAsyncDecryptStream();

    [[nodiscard]] Result init(AsyncBuffersPool& buffersPool, TlsConnection& tlsConnection,
                              Span<AsyncReadableStream::Request> readableRequests,
                              Span<AsyncWritableStream::Request> writableRequests);

    [[nodiscard]] bool hasReceivedCloseNotify() const;

  private:
    friend struct TlsAsyncTransport;

    TlsConnection*     connection = nullptr;
    TlsAsyncTransport* owner      = nullptr;

    size_t consumedInputBytes = 0;

    bool readableEnded     = false;
    bool inputBlocked      = false;
    bool discardInput      = false;
    bool controlBlocked    = false;
    bool drainingPlaintext = false;
    bool drainRequested    = false;

    [[nodiscard]] Result drainPlaintext(bool& madeProgress, bool& blocked);

    void pushReadableEndOnce();
    void stopSessionInput();
    bool resumeAfterBuffersAvailable();

    virtual Result asyncRead() override;
    virtual Result asyncResumeReading() override;
    virtual Result asyncWrite(AsyncBufferView::ID bufferID, Function<void(AsyncBufferView::ID)> cb) override;
    virtual bool   canEndWritable() override;
};

/// @brief Queue storage spans needed by `TlsAsyncTransport`.
struct SC_TLS_EXPORT TlsAsyncTransportQueues
{
    Span<AsyncReadableStream::Request> decryptReadableRequests;
    Span<AsyncWritableStream::Request> decryptWritableRequests;

    Span<AsyncReadableStream::Request> encryptReadableRequests;
    Span<AsyncWritableStream::Request> encryptWritableRequests;
};

/// @brief Optional transport behavior for `TlsAsyncTransport`.
struct SC_TLS_EXPORT TlsAsyncTransportOptions
{
    /// Send a lossless write-half-close alert on writable end. Requires supportsWriteHalfClose.
    /// Native providers must disable this and use explicit shutdownSession() for terminal closure.
    bool sendCloseNotifyOnWritableEnd = true;
};

/// @brief Async TLS transport exposing plaintext streams over encrypted async streams.
///
/// The transport drives the TLS handshake on the encrypted streams, then exposes `readable()` for decrypted incoming
/// plaintext and `writable()` for outgoing plaintext that will be encrypted and written to the encrypted transport.
struct SC_TLS_EXPORT TlsAsyncTransport
{
    TlsAsyncTransport();
    ~TlsAsyncTransport();

    TlsAsyncTransport(const TlsAsyncTransport&)            = delete;
    TlsAsyncTransport(TlsAsyncTransport&&)                 = delete;
    TlsAsyncTransport& operator=(const TlsAsyncTransport&) = delete;
    TlsAsyncTransport& operator=(TlsAsyncTransport&&)      = delete;

    [[nodiscard]] Result init(TlsBackend& backend, AsyncReadableStream& encryptedReadable,
                              AsyncWritableStream& encryptedWritable, AsyncBuffersPool& buffersPool,
                              const TlsAsyncTransportQueues& queues);
    [[nodiscard]] Result init(TlsBackend& backend, AsyncReadableStream& encryptedReadable,
                              AsyncWritableStream& encryptedWritable, AsyncBuffersPool& buffersPool,
                              const TlsAsyncTransportQueues& queues, const TlsAsyncTransportOptions& options);
    /// Removes TLS notifications and closes local state; it does not cancel caller-owned encrypted-stream I/O.
    /// Keep the encrypted streams and their buffer pool alive until their own I/O reclamation completes.
    /// Do not reclaim or reinitialize this adapter until any in-progress stream notification dispatch returns.
    [[nodiscard]] Result close();

    [[nodiscard]] Result startClient(const TlsClientOptions& options);
    [[nodiscard]] Result startServer(const TlsServerOptions& options);

    /// Reopens the plaintext writable after a protocol message boundary when closing alerts are disabled.
    [[nodiscard]] Result restartWritable();

    /// Sends a TLS closing alert and completes after all encrypted output has reached the underlying writable stream.
    /// May reply to a peer-first closing alert; it does not reopen application writes after TLS shutdown begins.
    /// Requires closing alerts on ordinary writable end to be disabled. Repeated shutdown is rejected.
    [[nodiscard]] Result shutdownWritable(Function<void(Result)>&& complete);

    /// Terminates the session after draining accepted writes and final encrypted output.
    /// Stops receiving application data; success does not imply that the peer sent a closing alert.
    /// Requires closing alerts on ordinary writable end to be disabled. Repeated shutdown is rejected.
    /// Pending native control processing rejects admission without changing the transport; drive input/output and
    /// retry.
    [[nodiscard]] Result shutdownSession(Function<void(Result)>&& complete);

    [[nodiscard]] bool isConnected() const;

    [[nodiscard]] AsyncReadableStream& readable() { return decryptStream; }
    [[nodiscard]] AsyncWritableStream& writable() { return encryptStream; }

    [[nodiscard]] const TlsConnection& getConnection() const { return connection; }
    [[nodiscard]] TlsConnection&       getConnection() { return connection; }

    Function<void()>       onConnected;
    Function<void(Result)> onError;

  private:
    friend struct TlsAsyncEncryptStream;
    friend struct TlsAsyncDecryptStream;
#if defined(SC_TLS_ENABLE_TEST_HOOKS) and SC_TLS_ENABLE_TEST_HOOKS
    friend struct TlsAsyncTestHooks;
#endif

    TlsConnection         connection;
    TlsAsyncHandshakePump handshakePump;
    TlsAsyncDecryptStream decryptStream;
    TlsAsyncEncryptStream encryptStream;

    AsyncReadableStream* encryptedReadable = nullptr;
    AsyncWritableStream* encryptedWritable = nullptr;
    AsyncBuffersPool*    buffersPool       = nullptr;

    TlsAsyncTransportQueues  queues;
    TlsAsyncTransportOptions options;

    bool initialized         = false;
    bool recordStreamsActive = false;
    bool replayEncryptedEnd  = false;
    bool closing             = false;
    bool sessionShutdown     = false;

    Result recordResult  = Result(true);
    bool   alertInFlight = false;
    void   finishFailure();

    Function<void(Result)> shutdownComplete;

    [[nodiscard]] Result initHandshake();
    [[nodiscard]] Result activateRecordStreams();
    [[nodiscard]] Result updateRecordListeners(bool adding);
    [[nodiscard]] Result beginShutdown(TlsCloseMode mode, Function<void(Result)>&& complete);
    [[nodiscard]] Result progressRecords(bool& blocked);

    void onRecordOutputDrained();

    void fail(Result result);

    void onHandshakeConnected();

    void onEncryptedData(AsyncBufferView::ID bufferID);
    void onEncryptedReadableEnd();
    void onEncryptedReadableError(Result result);
    void onEncryptedWritableError(Result result);
    void onPlaintextEncryptedData(AsyncBufferView::ID bufferID);
    void onEncryptedWritableDrain();
    void onEncryptedWritableBuffersAvailable();
    void onEncryptedWritableFinish();
    void onPlaintextEncryptedEnd();
};

/// @brief Fixed queue storage helper for `TlsAsyncTransport`.
template <size_t ReadableQueueSize = 4, size_t WritableQueueSize = 4>
struct TlsAsyncTransportStorage
{
    AsyncReadableStream::Request decryptReadableRequests[ReadableQueueSize];
    AsyncWritableStream::Request decryptWritableRequests[WritableQueueSize];

    AsyncReadableStream::Request encryptReadableRequests[ReadableQueueSize];
    AsyncWritableStream::Request encryptWritableRequests[WritableQueueSize];

    [[nodiscard]] TlsAsyncTransportQueues queues()
    {
        TlsAsyncTransportQueues result;
        result.decryptReadableRequests = {decryptReadableRequests, ReadableQueueSize};
        result.decryptWritableRequests = {decryptWritableRequests, WritableQueueSize};
        result.encryptReadableRequests = {encryptReadableRequests, ReadableQueueSize};
        result.encryptWritableRequests = {encryptWritableRequests, WritableQueueSize};
        return result;
    }
};

//! @}
} // namespace SC

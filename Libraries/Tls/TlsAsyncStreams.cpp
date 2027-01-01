// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#include "TlsAsyncStreams.h"

#include "../Common/Deferred.h"
#include "Internal/TlsCheck.h"

namespace SC
{
// Keep each callback and its registration error next to its event. When adding, retain
// the first failure; removing visits every event so it also rolls back partial registration.
template <typename Owner>
struct TlsStreamListeners
{
    Owner& owner;
    bool   adding;
    Result result = Result(true);

    template <typename Signature, Signature Owner::* Callback, typename EventType>
    void update(EventType& event, TlsError unavailable)
    {
        if (not adding)
            (void)event.template removeListener<Owner, Callback>(owner);
        else if (result)
            result = checkTls(event.template addListener<Owner, Callback>(owner), unavailable);
    }
};

// A fatal alert must follow all previously accepted writes. Submit one complete
// record and let the existing drain/error listeners finish the failure, even
// when write() completes synchronously. Never wait for unavailable pool space.
static bool writeFatalAlert(TlsConnection& connection, AsyncWritableStream& target, size_t size)
{
    AsyncBufferView::ID buffer;
    Span<char>          bytes;
    auto&               pool = target.getBuffersPool();
    if (not pool.requestNewBuffer(size, buffer, bytes))
        return false;
    const auto release  = MakeDeferred([&] { pool.unrefBuffer(buffer); });
    size_t     produced = 0;
    if (not connection.produceEncrypted(bytes, produced) or produced != size)
        return false;
    pool.setNewBufferSize(buffer, produced);
    return static_cast<bool>(target.write(buffer));
}

struct TlsStreamOutput
{
    size_t produced = 0;
    size_t capacity = 0;
    bool   blocked  = false;
    bool   canPush  = false;
};

using TlsProduceFunction = Result (TlsConnection::*)(Span<char>, size_t&);

static Result produceStreamOutput(AsyncReadableStream& stream, TlsConnection& connection, TlsProduceFunction produce,
                                  TlsStreamOutput& output)
{
    AsyncBufferView::ID buffer;
    Span<char>          bytes;
    if (not stream.getBufferOrPause(0, buffer, bytes))
    {
        output.blocked = true;
        return Result(true);
    }

    auto&      pool    = stream.getBuffersPool();
    const auto release = MakeDeferred([&] { pool.unrefBuffer(buffer); });
    output.capacity    = bytes.sizeInBytes();
    // A provider error can accompany a valid prefix. Release the buffer without publishing that prefix.
    SC_TRY((connection.*produce)(bytes, output.produced));
    output.canPush = output.produced > 0 and stream.push(buffer, output.produced);
    return Result(true);
}

TlsAsyncHandshakePump::TlsAsyncHandshakePump() {}

TlsAsyncHandshakePump::~TlsAsyncHandshakePump() { (void)close(); }

Result TlsAsyncHandshakePump::init(TlsConnection& tlsConnection, AsyncReadableStream& encryptedReadable,
                                   AsyncWritableStream& encryptedWritable)
{
    SC_TRY(close());

    alertInFlight = false;
    alertError    = Result(true);
    connection    = &tlsConnection;
    readable      = &encryptedReadable;
    writable      = &encryptedWritable;

    const Result listenerResult = updateListeners(true);
    if (not listenerResult)
    {
        (void)close();
        return listenerResult;
    }
    return Result(true);
}

Result TlsAsyncHandshakePump::close()
{
    closing = true;

    (void)updateListeners(false);
    if (writable != nullptr and pendingOutputBufferID.isValid())
        writable->getBuffersPool().unrefBuffer(pendingOutputBufferID);

    connection            = nullptr;
    readable              = nullptr;
    writable              = nullptr;
    pendingOutputBufferID = {};
    connectedEmitted      = false;
    inputEnded            = false;
    drainingEncrypted     = false;
    drainRequested        = false;
    outputInFlight        = false;
    closing               = false;
    return Result(true);
}

Result TlsAsyncHandshakePump::updateListeners(bool adding)
{
    TlsStreamListeners<TlsAsyncHandshakePump> listeners{*this, adding};
    if (readable != nullptr)
    {
        listeners.update<void(AsyncBufferView::ID), &TlsAsyncHandshakePump::onEncryptedData>(
            readable->eventData, TlsError::AsyncHandshakePumpReadableDataListenerUnavailable);
        listeners.update<void(Result), &TlsAsyncHandshakePump::fail>(
            readable->eventError, TlsError::AsyncHandshakePumpReadableErrorListenerUnavailable);
        listeners.update<void(), &TlsAsyncHandshakePump::onEncryptedReadableEnd>(
            readable->eventEnd, TlsError::AsyncHandshakePumpReadableEndListenerUnavailable);
    }
    if (writable != nullptr)
    {
        listeners.update<void(Result), &TlsAsyncHandshakePump::onEncryptedWritableError>(
            writable->eventError, TlsError::AsyncHandshakePumpWritableErrorListenerUnavailable);
        listeners.update<void(), &TlsAsyncHandshakePump::onEncryptedWritableDrain>(
            writable->eventDrain, TlsError::AsyncHandshakePumpWritableDrainListenerUnavailable);
    }
    return listeners.result;
}

Result TlsAsyncHandshakePump::startClient(const TlsClientOptions& options)
{
    SC_TRY(checkTls(connection != nullptr, TlsError::AsyncHandshakePumpInitNotCalled));
    SC_TRY(connection->startClient(options));
    return startReading();
}

Result TlsAsyncHandshakePump::startServer(const TlsServerOptions& options)
{
    SC_TRY(checkTls(connection != nullptr, TlsError::AsyncHandshakePumpInitNotCalled));
    SC_TRY(connection->startServer(options));
    return startReading();
}

Result TlsAsyncHandshakePump::startReading()
{
    SC_TRY(drainEncrypted());
    if (readable == nullptr)
        return Result(true);
    if (readable->canStart())
    {
        SC_TRY(readable->start());
    }
    else
        readable->resumeReading();
    maybeEmitConnected();
    return Result(true);
}

bool TlsAsyncHandshakePump::isConnected() const { return connectedEmitted and alertError and providerConnected(); }

bool TlsAsyncHandshakePump::providerConnected() const
{
    if (connection == nullptr)
        return false;
    // A single provider pass can authenticate Finished and the peer's close alert.
    const auto state = connection->getState();
    return state == TlsConnectionState::Connected or
           (state == TlsConnectionState::Closing and connection->hasReceivedCloseNotify());
}

Result TlsAsyncHandshakePump::consumeEncrypted(Span<const char> data)
{
    while (not data.empty())
    {
        size_t consumed = 0;
        SC_TRY(connection->consumeEncrypted(data, consumed));
        SC_TRY(checkTls(consumed <= data.sizeInBytes(), TlsError::AsyncHandshakePumpTLSConsumedTooMuchEncryptedData));
        // The input span expires on return. Never acknowledge a suffix the provider could not buffer.
        SC_TRY(checkTls(consumed != 0, TlsError::AsyncHandshakePumpTLSHandshakeInputMadeNoProgress));
        SC_TRY(data.sliceStart(consumed, data));
        SC_TRY(drainEncrypted());
        if (connection == nullptr)
            return Result(true);
    }
    return Result(true);
}

Result TlsAsyncHandshakePump::writePendingOutput()
{
    if (not pendingOutputBufferID.isValid())
    {
        return Result(true);
    }

    AsyncWritableStream* target = writable;
    outputInFlight              = true;
    Result writeResult          = target->write(pendingOutputBufferID);
    if (writable != target or not pendingOutputBufferID.isValid())
    {
        return writeResult;
    }
    if (writeResult)
    {
        target->getBuffersPool().unrefBuffer(pendingOutputBufferID);
        pendingOutputBufferID = {};
        return Result(true);
    }
    outputInFlight = false;
    return writeResult;
}

Result TlsAsyncHandshakePump::drainEncrypted()
{
    SC_TRY(checkTls(connection != nullptr, TlsError::AsyncHandshakePumpInitNotCalled));
    SC_TRY(checkTls(writable != nullptr, TlsError::AsyncHandshakePumpInitNotCalled));
    if (drainingEncrypted)
    {
        drainRequested = true;
        return Result(true);
    }

    drainingEncrypted        = true;
    drainRequested           = false;
    const auto resetDraining = MakeDeferred([this] { drainingEncrypted = false; });

    SC_TRY(writePendingOutput());
    while (connection != nullptr and writable != nullptr and not outputInFlight and not pendingOutputBufferID.isValid())
    {
        AsyncBufferView::ID outputBufferID;
        Span<char>          outputData;
        auto&               pool = writable->getBuffersPool();
        // No write is outstanding to wake us. Exhaustion cannot be treated
        // as a completed drain, even if the provider has reached Connected.
        SC_TRY(pool.requestNewBuffer(0, outputBufferID, outputData));

        size_t       produced       = 0;
        const Result producedResult = connection->produceEncrypted(outputData, produced);
        if (not producedResult or produced == 0)
        {
            pool.unrefBuffer(outputBufferID);
            return producedResult;
        }

        pool.setNewBufferSize(outputBufferID, produced);
        pendingOutputBufferID = outputBufferID;
        SC_TRY(writePendingOutput());
        if (connection == nullptr or writable == nullptr or outputInFlight or pendingOutputBufferID.isValid())
            break;

        if (produced < outputData.sizeInBytes() and not drainRequested and not connection->hasBufferedMessageInput())
        {
            return Result(true);
        }
        drainRequested = false;
    }
    return Result(true);
}

void TlsAsyncHandshakePump::maybeEmitConnected()
{
    if (alertError and not connectedEmitted and not drainingEncrypted and providerConnected() and
        not pendingOutputBufferID.isValid() and not outputInFlight)
    {
        connectedEmitted = true;
        if (onConnected.isValid())
        {
            onConnected();
        }
    }
}

void TlsAsyncHandshakePump::fail(Result result)
{
    if (closing or connection == nullptr or not alertError)
        return;
    alertError        = result;
    const size_t size = connection->pendingFatalAlertSize();
    if (size)
    {
        alertInFlight = true;
        if (writeFatalAlert(*connection, *writable, size))
            return;
        alertInFlight = false;
    }
    if (onError.isValid())
    {
        onError(result);
    }
}

void TlsAsyncHandshakePump::onEncryptedData(AsyncBufferView::ID bufferID)
{
    if (readable == nullptr or not alertError)
        return;
    Span<const char> data;
    Result           result = readable->getBuffersPool().getReadableData(bufferID, data);
    if (result)
    {
        result = consumeEncrypted(data);
    }
    if (result)
    {
        maybeEmitConnected();
    }
    else
    {
        fail(result);
    }
}

void TlsAsyncHandshakePump::finishAlert()
{
    if (alertInFlight)
    {
        alertInFlight = false;
        if (onError.isValid())
            onError(alertError);
    }
}

void TlsAsyncHandshakePump::onEncryptedWritableError(Result result)
{
    if (not alertError)
        return finishAlert();
    fail(result);
}

void TlsAsyncHandshakePump::onEncryptedWritableDrain()
{
    if (readable == nullptr)
        return;
    if (not alertError)
        return finishAlert();
    outputInFlight = false;
    // A bounded pool may have paused encrypted input while handshake output occupied every buffer.
    // Give the freed buffer to the socket read before asking the provider for more output.
    readable->resumeReading();
    if (connection == nullptr)
        return;
    Result result = drainEncrypted();
    if (result)
    {
        maybeEmitConnected();
    }
    else
    {
        fail(result);
    }
}

void TlsAsyncHandshakePump::onEncryptedReadableEnd()
{
    inputEnded = true;
    if (not providerConnected())
    {
        fail(Result::Error(TlsResultCategory, TlsError::AsyncHandshakePumpEncryptedStreamEndedDuringHandshake));
    }
}

TlsAsyncEncryptStream::TlsAsyncEncryptStream() {}

Result TlsAsyncEncryptStream::init(AsyncBuffersPool& buffersPool, TlsConnection& tlsConnection,
                                   Span<AsyncReadableStream::Request> readableRequests,
                                   Span<AsyncWritableStream::Request> writableRequests, bool sendClosingAlert)
{
    SC_TRY(checkTls(not sendClosingAlert or
                        TlsBackend::capabilitiesOf(tlsConnection.getInfo().backend).supportsWriteHalfClose,
                    TlsError::ConnectionWriteHalfCloseUnsupported));
    connection           = &tlsConnection;
    sendCloseNotifyOnEnd = sendClosingAlert;
    closeMode            = TlsCloseMode::WriteHalfClose;
    consumedInputBytes   = 0;
    closeNotifyComplete  = false;
    readableEnded        = false;
    drainingEncrypted    = false;
    drainRequested       = false;
    outputBlocked        = false;
    controlBlocked       = false;
    writerDeferred       = false;
    owner                = nullptr;
    return AsyncDuplexStream::init(buffersPool, readableRequests, writableRequests);
}

Result TlsAsyncEncryptStream::setSendCloseNotifyOnEnd(bool enabled, TlsCloseMode mode)
{
    SC_TRY(checkTls(mode == TlsCloseMode::WriteHalfClose or mode == TlsCloseMode::Session,
                    TlsError::ConnectionCloseModeInvalid));
    SC_TRY(
        (not enabled or mode == TlsCloseMode::Session or
         (connection != nullptr and TlsBackend::capabilitiesOf(connection->getInfo().backend).supportsWriteHalfClose))
            ? Result(true)
            : Result::Error(TlsResultCategory, TlsError::ConnectionWriteHalfCloseUnsupported));
    sendCloseNotifyOnEnd = enabled;
    closeMode            = mode;
    return Result(true);
}

void TlsAsyncEncryptStream::pushReadableEndOnce()
{
    if (not readableEnded)
    {
        readableEnded = true;
        AsyncReadableStream::pushEnd();
    }
}

Result TlsAsyncEncryptStream::drainEncrypted(bool& madeProgress, bool& blocked, bool readDriven)
{
    madeProgress = false;
    blocked      = false;
    if (drainingEncrypted)
    {
        drainRequested = true;
        return Result(true);
    }

    drainingEncrypted        = true;
    drainRequested           = false;
    const auto resetDraining = MakeDeferred(
        [this, &madeProgress, &blocked]
        {
            drainingEncrypted = false;
            if (madeProgress and not blocked and owner != nullptr)
                owner->onRecordOutputDrained();
        });
    for (;;)
    {
        TlsStreamOutput output;
        SC_TRY(produceStreamOutput(*this, *connection, &TlsConnection::produceEncrypted, output));
        if (output.blocked)
        {
            blocked = true;
            return Result(true);
        }
        madeProgress = madeProgress or output.produced > 0;
        if (AsyncReadableStream::hasBeenDestroyed() or (owner != nullptr and not owner->recordResult))
            return Result(true);
        if (output.canPush)
        {
            AsyncReadableStream::reactivate(true);
            if (readDriven)
            {
                return Result(true);
            }
        }

        if (output.produced < output.capacity and not drainRequested and
            (not output.produced or not connection->hasBufferedMessageInput()))
        {
            return Result(true);
        }
        drainRequested = false;
    }
}

Result TlsAsyncEncryptStream::asyncRead()
{
    if (owner != nullptr)
        SC_TRY(owner->recordResult);
    SC_TRY(checkTls(connection != nullptr, TlsError::AsyncEncryptStreamInitNotCalled));
    bool madeProgress = false;
    bool blocked      = false;
    return drainEncrypted(madeProgress, blocked, true);
}

void TlsAsyncEncryptStream::resumeAfterEncryptedWrite()
{
    AsyncReadableStream::resumeReading();
    if (AsyncReadableStream::hasBeenDestroyed() or AsyncWritableStream::hasBeenDestroyed() or
        (owner != nullptr and not owner->recordResult))
        return;
    if (drainingEncrypted)
    {
        drainRequested = true;
    }
    else if (outputBlocked and not connection->hasPendingControl())
    {
        outputBlocked         = false;
        controlBlocked        = false;
        writerDeferred        = false;
        const bool restoreEnd = AsyncWritableStream::isEndingWritable();
        AsyncWritableStream::stop();
        AsyncWritableStream::resumeWriting();
        if (restoreEnd)
        {
            AsyncWritableStream::end();
        }
    }
}

Result TlsAsyncEncryptStream::asyncWrite(AsyncBufferView::ID bufferID, Function<void(AsyncBufferView::ID)> cb)
{
    if (owner != nullptr)
        SC_TRY(owner->recordResult);
    SC_TRY(checkTls(connection != nullptr, TlsError::AsyncEncryptStreamInitNotCalled));

    Span<const char> sourceData;
    SC_TRY(AsyncReadableStream::getBuffersPool().getReadableData(bufferID, sourceData));

    Span<const char> inputData;
    SC_TRY(sourceData.sliceStart(consumedInputBytes, inputData));
    for (;;)
    {
        const bool hasInput = not inputData.empty();
        size_t     consumed = 0;
        if (hasInput)
        {
            SC_TRY(connection->consumePlaintext(inputData, consumed));
            SC_TRY(
                checkTls(consumed <= inputData.sizeInBytes(), TlsError::AsyncEncryptStreamTLSConsumedTooMuchPlaintext));
            consumedInputBytes += consumed;
            SC_TRY(inputData.sliceStart(consumed, inputData));
        }

        bool drained = false;
        bool blocked = false;
        SC_TRY(drainEncrypted(drained, blocked, false));
        if (AsyncWritableStream::hasBeenDestroyed())
        {
            consumedInputBytes = 0;
            return Result(true);
        }
        if (owner != nullptr)
            SC_TRY(owner->recordResult);
        if (blocked or (hasInput and ((consumed == 0 and connection->hasPendingControl()) or drainingEncrypted)))
        {
            outputBlocked = true;
            if (hasInput)
            {
                controlBlocked = connection->hasPendingControl();
                writerDeferred = drainingEncrypted;
            }
            return AsyncWritableStream::unshift(bufferID, move(cb));
        }
        // Run a final drain even when the last input bytes have already been consumed.
        if (not hasInput)
            break;
        SC_TRY(checkTls(consumed > 0 or drained, TlsError::AsyncEncryptStreamTLSPlaintextPumpMadeNoProgress));
    }

    auto callbackCopy  = move(cb);
    consumedInputBytes = 0;
    AsyncWritableStream::finishedWriting(bufferID, move(callbackCopy), Result(true));
    return Result(true);
}

bool TlsAsyncEncryptStream::canEndWritable()
{
    if (owner != nullptr and not owner->recordResult)
        return false;
    if (connection == nullptr)
    {
        AsyncWritableStream::emitError(Result::Error(TlsResultCategory, TlsError::AsyncEncryptStreamInitNotCalled));
        return true;
    }

    if (not sendCloseNotifyOnEnd)
    {
        return true;
    }

    for (;;)
    {
        if (not closeNotifyComplete and (connection->getState() == TlsConnectionState::Connected or
                                         connection->getState() == TlsConnectionState::Closing or
                                         connection->getState() == TlsConnectionState::ClosingSession))
        {
            Result closeResult = closeMode == TlsCloseMode::Session ? connection->closeSession(closeNotifyComplete)
                                                                    : connection->closeNotify(closeNotifyComplete);
            if (not closeResult)
            {
                AsyncWritableStream::emitError(closeResult);
                return true;
            }
        }

        bool   drained = false;
        bool   blocked = false;
        Result drain   = drainEncrypted(drained, blocked, false);
        if (not drain)
        {
            AsyncWritableStream::emitError(drain);
            return true;
        }
        if (AsyncReadableStream::hasBeenDestroyed() or AsyncWritableStream::hasBeenDestroyed() or
            (owner != nullptr and not owner->recordResult))
            return false;
        if (blocked)
        {
            outputBlocked = true;
            return false;
        }
        if (closeNotifyComplete)
        {
            pushReadableEndOnce();
            return true;
        }
        if (not drained)
        {
            AsyncWritableStream::emitError(
                Result::Error(TlsResultCategory, TlsError::AsyncEncryptStreamCloseNotifyMadeNoProgress));
            return true;
        }
    }
}

TlsAsyncDecryptStream::TlsAsyncDecryptStream() {}

Result TlsAsyncDecryptStream::init(AsyncBuffersPool& buffersPool, TlsConnection& tlsConnection,
                                   Span<AsyncReadableStream::Request> readableRequests,
                                   Span<AsyncWritableStream::Request> writableRequests)
{
    connection         = &tlsConnection;
    consumedInputBytes = 0;
    readableEnded      = false;
    inputBlocked       = false;
    discardInput       = false;
    controlBlocked     = false;
    drainingPlaintext  = false;
    drainRequested     = false;
    owner              = nullptr;
    return AsyncDuplexStream::init(buffersPool, readableRequests, writableRequests);
}

bool TlsAsyncDecryptStream::hasReceivedCloseNotify() const
{
    return connection != nullptr and connection->hasReceivedCloseNotify();
}

bool TlsAsyncDecryptStream::resumeAfterBuffersAvailable()
{
    if (drainingPlaintext)
    {
        drainRequested = true;
        return false;
    }
    if (not inputBlocked and not controlBlocked)
        return false;
    inputBlocked   = false;
    controlBlocked = false;
    if (not discardInput)
        AsyncReadableStream::resumeReading();
    if (not AsyncWritableStream::hasBeenDestroyed())
        AsyncWritableStream::resumeWriting();
    return true;
}

void TlsAsyncDecryptStream::stopSessionInput()
{
    discardInput = true;
    if (not AsyncReadableStream::canStart())
        AsyncReadableStream::pause();
}

void TlsAsyncDecryptStream::pushReadableEndOnce()
{
    if (not readableEnded)
    {
        readableEnded = true;
        AsyncReadableStream::pushEnd();
    }
}

Result TlsAsyncDecryptStream::drainPlaintext(bool& madeProgress, bool& blocked)
{
    madeProgress = false;
    blocked      = false;
    if (drainingPlaintext)
    {
        drainRequested = true;
        blocked        = true;
        return Result(true);
    }
    drainingPlaintext        = true;
    const auto resetDraining = MakeDeferred(
        [this, &blocked]
        {
            drainingPlaintext = false;
            if (drainRequested and not blocked and not discardInput and not AsyncReadableStream::hasBeenDestroyed())
                (void)resumeAfterBuffersAvailable();
        });
    while (not discardInput)
    {
        drainRequested = false;
        controlBlocked = false;
        TlsStreamOutput output;
        SC_TRY(produceStreamOutput(*this, *connection, &TlsConnection::producePlaintext, output));
        if (output.blocked)
        {
            blocked      = true;
            inputBlocked = true;
            return Result(true);
        }
        madeProgress = madeProgress or output.produced > 0;
        if (discardInput or AsyncReadableStream::hasBeenDestroyed() or (owner != nullptr and not owner->recordResult))
            return Result(true);
        const bool wasPending = connection->hasPendingControl();
        if (owner != nullptr)
        {
            bool outputBlocked = false;
            SC_TRY(owner->progressRecords(outputBlocked));
            if (discardInput or AsyncReadableStream::hasBeenDestroyed() or owner == nullptr or not owner->recordResult)
                return Result(true);
            controlBlocked = outputBlocked or connection->hasPendingControl();
        }
        if (output.canPush)
        {
            // reactivate() may invoke asyncRead synchronously; the current provider/buffer pass is finished.
            drainingPlaintext = false;
            AsyncReadableStream::reactivate(true);
            return Result(true);
        }

        if (hasReceivedCloseNotify())
        {
            pushReadableEndOnce();
            return Result(true);
        }

        if (output.produced < output.capacity and not drainRequested and
            not(wasPending and not connection->hasPendingControl()))
        {
            return Result(true);
        }
    }
    return Result(true);
}

Result TlsAsyncDecryptStream::asyncRead()
{
    if (owner != nullptr)
        SC_TRY(owner->recordResult);
    SC_TRY(checkTls(connection != nullptr, TlsError::AsyncDecryptStreamInitNotCalled));
    bool madeProgress = false;
    bool blocked      = false;
    SC_TRY(drainPlaintext(madeProgress, blocked));
    return Result(true);
}

Result TlsAsyncDecryptStream::asyncResumeReading() { return asyncRead(); }

Result TlsAsyncDecryptStream::asyncWrite(AsyncBufferView::ID bufferID, Function<void(AsyncBufferView::ID)> cb)
{
    if (owner != nullptr)
        SC_TRY(owner->recordResult);
    SC_TRY(checkTls(connection != nullptr, TlsError::AsyncDecryptStreamInitNotCalled));

    Span<const char> sourceData;
    SC_TRY(AsyncReadableStream::getBuffersPool().getReadableData(bufferID, sourceData));

    Span<const char> inputData;
    SC_TRY(sourceData.sliceStart(consumedInputBytes, inputData));
    for (;;)
    {
        const bool hasInput = not discardInput and not inputData.empty();
        size_t     consumed = 0;
        if (hasInput)
        {
            SC_TRY(connection->consumeEncrypted(inputData, consumed));
            SC_TRY(checkTls(consumed <= inputData.sizeInBytes(),
                            TlsError::AsyncDecryptStreamTLSConsumedTooMuchEncryptedData));
            consumedInputBytes += consumed;
            SC_TRY(inputData.sliceStart(consumed, inputData));
        }

        bool drained = false;
        bool blocked = false;
        SC_TRY(drainPlaintext(drained, blocked));
        if (AsyncWritableStream::hasBeenDestroyed())
        {
            consumedInputBytes = 0;
            return Result(true);
        }
        if (owner != nullptr)
            SC_TRY(owner->recordResult);
        if (blocked)
        {
            inputBlocked = true;
            SC_TRY(AsyncWritableStream::unshift(bufferID, move(cb)));
            AsyncWritableStream::stop();
            return Result(true);
        }
        // Run a final drain even when the last input bytes have already been consumed.
        if (not hasInput)
            break;
        SC_TRY(checkTls(consumed > 0 or drained, TlsError::AsyncDecryptStreamTLSEncryptedPumpMadeNoProgress));
    }

    auto callbackCopy  = move(cb);
    consumedInputBytes = 0;
    inputBlocked       = false;
    AsyncWritableStream::finishedWriting(bufferID, move(callbackCopy), Result(true));
    return Result(true);
}

bool TlsAsyncDecryptStream::canEndWritable()
{
    if (owner != nullptr and not owner->recordResult)
        return false;
    if (connection == nullptr)
    {
        AsyncWritableStream::emitError(Result::Error(TlsResultCategory, TlsError::AsyncDecryptStreamInitNotCalled));
        return true;
    }

    bool   drained = false;
    bool   blocked = false;
    Result drain   = drainPlaintext(drained, blocked);
    if (not drain)
    {
        AsyncWritableStream::emitError(drain);
        return true;
    }
    if (AsyncReadableStream::hasBeenDestroyed() or AsyncWritableStream::hasBeenDestroyed() or
        (owner != nullptr and not owner->recordResult))
        return false;
    if (blocked)
    {
        return false;
    }
    if (discardInput)
        return true;
    if (not hasReceivedCloseNotify())
    {
        AsyncWritableStream::emitError(
            Result::Error(TlsResultCategory, TlsError::AsyncDecryptStreamEncryptedStreamEndedWithoutCloseNotify));
        return true;
    }
    pushReadableEndOnce();
    return true;
}

TlsAsyncTransport::TlsAsyncTransport() {}

TlsAsyncTransport::~TlsAsyncTransport() { (void)close(); }

Result TlsAsyncTransport::init(TlsBackend& backend, AsyncReadableStream& newEncryptedReadable,
                               AsyncWritableStream& newEncryptedWritable, AsyncBuffersPool& newBuffersPool,
                               const TlsAsyncTransportQueues& newQueues)
{
    TlsAsyncTransportOptions defaultOptions;
    return init(backend, newEncryptedReadable, newEncryptedWritable, newBuffersPool, newQueues, defaultOptions);
}

Result TlsAsyncTransport::init(TlsBackend& backend, AsyncReadableStream& newEncryptedReadable,
                               AsyncWritableStream& newEncryptedWritable, AsyncBuffersPool& newBuffersPool,
                               const TlsAsyncTransportQueues& newQueues, const TlsAsyncTransportOptions& newOptions)
{
    SC_TRY(checkTls(not newOptions.sendCloseNotifyOnWritableEnd or backend.getCapabilities().supportsWriteHalfClose,
                    TlsError::ConnectionWriteHalfCloseUnsupported));
    SC_TRY(close());

    SC_TRY(checkTls(not newQueues.decryptReadableRequests.empty(),
                    TlsError::AsyncTransportDecryptReadableRequestQueueEmpty));
    SC_TRY(checkTls(not newQueues.decryptWritableRequests.empty(),
                    TlsError::AsyncTransportDecryptWritableRequestQueueEmpty));
    SC_TRY(checkTls(not newQueues.encryptReadableRequests.empty(),
                    TlsError::AsyncTransportEncryptReadableRequestQueueEmpty));
    SC_TRY(checkTls(not newQueues.encryptWritableRequests.empty(),
                    TlsError::AsyncTransportEncryptWritableRequestQueueEmpty));

    SC_TRY(connection.init(backend));

    encryptedReadable = &newEncryptedReadable;
    encryptedWritable = &newEncryptedWritable;
    buffersPool       = &newBuffersPool;
    queues            = newQueues;
    options           = newOptions;
    initialized       = true;
    closing           = false;
    sessionShutdown   = false;
    recordResult      = Result(true);
    return Result(true);
}

Result TlsAsyncTransport::close()
{
    alertInFlight       = false;
    closing             = true;
    decryptStream.owner = nullptr;
    encryptStream.owner = nullptr;
    if (encryptedWritable != nullptr)
    {
        (void)encryptedWritable->eventFinish
            .removeListener<TlsAsyncTransport, &TlsAsyncTransport::onEncryptedWritableFinish>(*this);
    }
    shutdownComplete = {};
    (void)updateRecordListeners(false);
    const Result handshakeCloseResult = handshakePump.close();

    const bool destroyRecordStreams = recordStreamsActive;
    recordStreamsActive             = false;
    replayEncryptedEnd              = false;
    if (destroyRecordStreams)
    {
        decryptStream.AsyncReadableStream::destroy();
        decryptStream.AsyncWritableStream::destroy();
        encryptStream.AsyncReadableStream::destroy();
        encryptStream.AsyncWritableStream::destroy();
    }

    const Result connectionCloseResult = connection.close();

    encryptedReadable = nullptr;
    encryptedWritable = nullptr;
    buffersPool       = nullptr;
    queues            = {};
    options           = {};
    initialized       = false;
    closing           = false;
    return handshakeCloseResult ? connectionCloseResult : handshakeCloseResult;
}

Result TlsAsyncTransport::startClient(const TlsClientOptions& clientOptions)
{
    SC_TRY(initHandshake());
    return handshakePump.startClient(clientOptions);
}

Result TlsAsyncTransport::startServer(const TlsServerOptions& serverOptions)
{
    SC_TRY(initHandshake());
    return handshakePump.startServer(serverOptions);
}

Result TlsAsyncTransport::initHandshake()
{
    SC_TRY(recordResult);
    SC_TRY(checkTls(initialized, TlsError::AsyncTransportInitNotCalled));
    SC_TRY(handshakePump.init(connection, *encryptedReadable, *encryptedWritable));
    handshakePump.onConnected.bind<TlsAsyncTransport, &TlsAsyncTransport::onHandshakeConnected>(*this);
    handshakePump.onError.bind<TlsAsyncTransport, &TlsAsyncTransport::fail>(*this);
    return Result(true);
}

Result TlsAsyncTransport::restartWritable()
{
    SC_TRY(recordResult);
    SC_TRY(checkTls(not sessionShutdown, TlsError::AsyncTransportConnectionNotWritable));
    SC_TRY(checkTls(initialized and recordStreamsActive, TlsError::AsyncTransportNotConnected));
    SC_TRY(checkTls(not options.sendCloseNotifyOnWritableEnd,
                    TlsError::AsyncTransportCannotRestartWritableThatSendsCloseNotify));
    SC_TRY(checkTls(connection.getState() == TlsConnectionState::Connected,
                    TlsError::AsyncTransportConnectionNotWritable));
    return encryptStream.AsyncWritableStream::init(*buffersPool);
}

Result TlsAsyncTransport::shutdownWritable(Function<void(Result)>&& complete)
{
    return beginShutdown(TlsCloseMode::WriteHalfClose, move(complete));
}

Result TlsAsyncTransport::shutdownSession(Function<void(Result)>&& complete)
{
    return beginShutdown(TlsCloseMode::Session, move(complete));
}

Result TlsAsyncTransport::beginShutdown(TlsCloseMode mode, Function<void(Result)>&& complete)
{
    SC_TRY(recordResult);
    SC_TRY(checkTls(complete.isValid(), TlsError::AsyncTransportShutdownCallbackInvalid));
    SC_TRY(checkTls(not shutdownComplete.isValid() and not sessionShutdown,
                    TlsError::AsyncTransportShutdownAlreadyPending));
    SC_TRY(checkTls(initialized and recordStreamsActive, TlsError::AsyncTransportNotConnected));
    SC_TRY(checkTls(not options.sendCloseNotifyOnWritableEnd,
                    TlsError::AsyncTransportWritableAlreadySendsCloseNotifyWhenEnding));
    SC_TRY(checkTls(mode == TlsCloseMode::Session or
                        TlsBackend::capabilitiesOf(connection.getInfo().backend).supportsWriteHalfClose,
                    TlsError::ConnectionWriteHalfCloseUnsupported));
    const TlsConnectionState state = connection.getState();
    SC_TRY(checkTls((state == TlsConnectionState::Connected or
                     (state == TlsConnectionState::Closing and connection.hasReceivedCloseNotify())) and
                        not encryptStream.AsyncReadableStream::isEnded(),
                    TlsError::AsyncTransportConnectionNotWritable));
    // Session shutdown stops input, so admission must precede any mutation while SSPI still needs that input.
    SC_TRY(checkTls(not connection.hasPendingControl(), TlsError::ConnectionSchannelControlPending));

    SC_TRY(checkTls(
        encryptedWritable->eventFinish.addListener<TlsAsyncTransport, &TlsAsyncTransport::onEncryptedWritableFinish>(
            *this),
        TlsError::AsyncTransportEncryptedWritableFinishListenerUnavailable));
    auto removeFinishListener = MakeDeferred(
        [this]
        {
            (void)encryptedWritable->eventFinish
                .removeListener<TlsAsyncTransport, &TlsAsyncTransport::onEncryptedWritableFinish>(*this);
        });
    // Closing alerts can be reciprocal without reopening application writes.
    if (not encryptStream.AsyncWritableStream::isStillWriting())
        SC_TRY(encryptStream.AsyncWritableStream::init(*buffersPool));
    SC_TRY(encryptStream.setSendCloseNotifyOnEnd(true, mode));
    removeFinishListener.disarm();

    shutdownComplete = move(complete);
    if (mode == TlsCloseMode::Session)
    {
        sessionShutdown = true;
        if (not encryptedReadable->canStart())
            encryptedReadable->pause();
        if (not recordStreamsActive)
            return Result(true);
        decryptStream.stopSessionInput();
        if (not recordStreamsActive)
            return Result(true);
    }
    if (not encryptStream.AsyncWritableStream::isEndingWritable())
        encryptStream.AsyncWritableStream::end();
    if (recordStreamsActive and sessionShutdown)
        (void)decryptStream.resumeAfterBuffersAvailable();
    return Result(true);
}

bool TlsAsyncTransport::isConnected() const
{
    return initialized and recordResult and connection.getState() == TlsConnectionState::Connected and
           recordStreamsActive;
}

Result TlsAsyncTransport::activateRecordStreams()
{
    SC_TRY(checkTls(initialized, TlsError::AsyncTransportInitNotCalled));
    replayEncryptedEnd = handshakePump.inputEnded;
    SC_TRY(handshakePump.close());
    SC_TRY(
        decryptStream.init(*buffersPool, connection, queues.decryptReadableRequests, queues.decryptWritableRequests));
    SC_TRY(encryptStream.init(*buffersPool, connection, queues.encryptReadableRequests, queues.encryptWritableRequests,
                              options.sendCloseNotifyOnWritableEnd));
    decryptStream.owner = this;
    encryptStream.owner = this;
    // The transport owns this stream and may reopen it from an eventFinish listener for the next protocol message.
    encryptStream.AsyncWritableStream::setAutoDestroy(false);
    recordStreamsActive         = true;
    const Result listenerResult = updateRecordListeners(true);
    if (not listenerResult)
    {
        (void)updateRecordListeners(false);
        return listenerResult;
    }
    SC_TRY(encryptStream.AsyncReadableStream::start());
    if (not replayEncryptedEnd)
        encryptedReadable->resumeReading();
    return Result(true);
}

Result TlsAsyncTransport::updateRecordListeners(bool adding)
{
    TlsStreamListeners<TlsAsyncTransport> listeners{*this, adding};
    if (encryptedReadable != nullptr)
    {
        listeners.update<void(AsyncBufferView::ID), &TlsAsyncTransport::onEncryptedData>(
            encryptedReadable->eventData, TlsError::AsyncTransportEncryptedReadableDataListenerUnavailable);
        listeners.update<void(), &TlsAsyncTransport::onEncryptedReadableEnd>(
            encryptedReadable->eventEnd, TlsError::AsyncTransportEncryptedReadableEndListenerUnavailable);
        listeners.update<void(Result), &TlsAsyncTransport::onEncryptedReadableError>(
            encryptedReadable->eventError, TlsError::AsyncTransportEncryptedReadableErrorListenerUnavailable);
    }
    if (encryptedWritable != nullptr)
    {
        listeners.update<void(Result), &TlsAsyncTransport::onEncryptedWritableError>(
            encryptedWritable->eventError, TlsError::AsyncTransportEncryptedWritableErrorListenerUnavailable);
        listeners.update<void(), &TlsAsyncTransport::onEncryptedWritableDrain>(
            encryptedWritable->eventDrain, TlsError::AsyncTransportEncryptedWritableDrainListenerUnavailable);
        listeners.update<void(), &TlsAsyncTransport::onEncryptedWritableBuffersAvailable>(
            encryptedWritable->eventFinish, TlsError::AsyncTransportEncryptedWritableFinishListenerUnavailable);
    }
    listeners.update<void(AsyncBufferView::ID), &TlsAsyncTransport::onPlaintextEncryptedData>(
        encryptStream.AsyncReadableStream::eventData, TlsError::AsyncTransportEncryptedOutputDataListenerUnavailable);
    listeners.update<void(), &TlsAsyncTransport::onPlaintextEncryptedEnd>(
        encryptStream.AsyncReadableStream::eventEnd, TlsError::AsyncTransportEncryptedOutputEndListenerUnavailable);
    listeners.update<void(Result), &TlsAsyncTransport::fail>(
        decryptStream.AsyncReadableStream::eventError, TlsError::AsyncTransportDecryptReadableErrorListenerUnavailable);
    listeners.update<void(Result), &TlsAsyncTransport::fail>(
        decryptStream.AsyncWritableStream::eventError, TlsError::AsyncTransportDecryptWritableErrorListenerUnavailable);
    listeners.update<void(Result), &TlsAsyncTransport::fail>(
        encryptStream.AsyncReadableStream::eventError, TlsError::AsyncTransportEncryptReadableErrorListenerUnavailable);
    listeners.update<void(Result), &TlsAsyncTransport::fail>(
        encryptStream.AsyncWritableStream::eventError, TlsError::AsyncTransportEncryptWritableErrorListenerUnavailable);
    return listeners.result;
}

Result TlsAsyncTransport::progressRecords(bool& blocked)
{
    blocked = false;
    SC_TRY(recordResult);
    if (not recordStreamsActive or sessionShutdown)
        return Result(true);
    if (encryptStream.drainingEncrypted)
    {
        encryptStream.drainRequested = true;
        blocked                      = true;
        return Result(true);
    }
    bool madeProgress = false;
    SC_TRY(encryptStream.drainEncrypted(madeProgress, blocked, false));
    if (not blocked and recordStreamsActive and recordResult and
        (encryptStream.controlBlocked or encryptStream.writerDeferred) and not connection.hasPendingControl())
        encryptStream.resumeAfterEncryptedWrite();
    return recordResult;
}

void TlsAsyncTransport::onRecordOutputDrained()
{
    if (recordStreamsActive and recordResult and not sessionShutdown and
        connection.getState() == TlsConnectionState::Connected)
    {
        if (encryptStream.writerDeferred and not connection.hasPendingControl())
            encryptStream.resumeAfterEncryptedWrite();
        if (not recordStreamsActive or not recordResult)
            return;
        (void)decryptStream.resumeAfterBuffersAvailable();
    }
}

void TlsAsyncTransport::fail(Result result)
{
    if (closing or not initialized or not recordResult)
    {
        return;
    }
    recordResult      = result;
    const size_t size = recordStreamsActive ? connection.pendingFatalAlertSize() : 0;
    if (size)
    {
        alertInFlight = true;
        if (writeFatalAlert(connection, *encryptedWritable, size))
            return;
    }
    finishFailure();
}

void TlsAsyncTransport::finishFailure()
{
    alertInFlight       = false;
    const Result result = recordResult;
    if (shutdownComplete.isValid())
    {
        (void)encryptedWritable->eventFinish
            .removeListener<TlsAsyncTransport, &TlsAsyncTransport::onEncryptedWritableFinish>(*this);
        Function<void(Result)> complete = move(shutdownComplete);
        complete(result);
    }
    else if (onError.isValid())
    {
        onError(result);
    }
}

void TlsAsyncTransport::onHandshakeConnected()
{
    if (not initialized or not recordResult)
        return;
    const Result result = activateRecordStreams();
    if (not result)
    {
        fail(result);
        return;
    }
    if (onConnected.isValid())
    {
        onConnected();
    }
    // The application can now consume buffered plaintext. close() clears this latch on reuse.
    if (replayEncryptedEnd)
        onEncryptedReadableEnd();
}

void TlsAsyncTransport::onEncryptedData(AsyncBufferView::ID bufferID)
{
    if (not recordStreamsActive or sessionShutdown or not recordResult)
        return;
    Result result = decryptStream.write(bufferID);
    if (not result)
    {
        fail(result);
    }
}

void TlsAsyncTransport::onEncryptedReadableEnd()
{
    replayEncryptedEnd = false;
    if (recordStreamsActive and not sessionShutdown and recordResult)
    {
        decryptStream.AsyncWritableStream::end();
    }
}

void TlsAsyncTransport::onEncryptedReadableError(Result result)
{
    if (sessionShutdown)
        return;
    // epoll may report HUP in the same readiness cycle as the peer's closing alert.
    // Once the provider accepted close_notify, the TCP shutdown is orderly.
    if (recordStreamsActive and connection.hasReceivedCloseNotify())
    {
        return;
    }
    fail(result);
}

void TlsAsyncTransport::onEncryptedWritableError(Result result)
{
    if (alertInFlight)
        finishFailure();
    else
        fail(result);
}

void TlsAsyncTransport::onPlaintextEncryptedData(AsyncBufferView::ID bufferID)
{
    if (not recordStreamsActive or not recordResult)
        return;
    Result result = encryptedWritable->write(bufferID);
    if (not result)
    {
        fail(result);
    }
}

void TlsAsyncTransport::onEncryptedWritableDrain()
{
    if (alertInFlight)
        return finishFailure();
    onEncryptedWritableBuffersAvailable();
    if (recordStreamsActive and recordResult)
        encryptStream.resumeAfterEncryptedWrite();
}

void TlsAsyncTransport::onEncryptedWritableBuffersAvailable()
{
    if (recordStreamsActive and recordResult)
    {
        (void)decryptStream.resumeAfterBuffersAvailable();
        if (recordStreamsActive and recordResult and not sessionShutdown and not encryptedReadable->hasBeenDestroyed())
            encryptedReadable->resumeReading();
    }
}

void TlsAsyncTransport::onEncryptedWritableFinish()
{
    if (encryptedWritable == nullptr or not recordResult)
        return;
    (void)encryptedWritable->eventFinish
        .removeListener<TlsAsyncTransport, &TlsAsyncTransport::onEncryptedWritableFinish>(*this);
    if (shutdownComplete.isValid())
    {
        Function<void(Result)> complete = move(shutdownComplete);
        complete(Result(true));
    }
}

void TlsAsyncTransport::onPlaintextEncryptedEnd()
{
    if (encryptedWritable != nullptr and recordResult)
    {
        encryptedWritable->end();
    }
}

} // namespace SC

#if SC_PLATFORM_APPLE && defined(__BLOCKS__)
#include "Internal/TlsApplePem.h"
#include "TlsNetwork.h"

#include <arpa/inet.h>
#include <dlfcn.h>
#include <stdlib.h>
#include <string.h>

#include "Internal/TlsNetworkConnection.inl"
#include "Internal/TlsNetworkEventRing.inl"
#include "Internal/TlsNetworkIdentity.inl"
#include "Internal/TlsNetworkListener.inl"
#include "Internal/TlsNetworkRuntime.inl"
#endif

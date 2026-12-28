// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#include "HttpConnection.h"
#include "Internal/HttpStringIterator.h"

#include "../AsyncStreams/ZLibTransformStreams.h"
#include "../Common/Deferred.h"
#include "Internal/HttpFixedBufferWriter.inl"
#include "Internal/HttpParsedHeaders.inl"

namespace
{
static bool scHttpHexValue(char current, uint8_t& value)
{
    if (current >= '0' and current <= '9')
    {
        value = static_cast<uint8_t>(current - '0');
        return true;
    }
    if (current >= 'a' and current <= 'f')
    {
        value = static_cast<uint8_t>(10 + current - 'a');
        return true;
    }
    if (current >= 'A' and current <= 'F')
    {
        value = static_cast<uint8_t>(10 + current - 'A');
        return true;
    }
    return false;
}

static bool scHttpTransferEncodingIsChunked(SC::StringSpan value)
{
    SC::HttpStringIterator it(value);
    while (it.match(' ') or it.match('\t'))
    {
        if (not it.stepForward())
        {
            break;
        }
    }
    const auto start = it;
    while (not it.isAtEnd() and not it.match(' ') and not it.match('\t'))
    {
        if (not it.stepForward())
        {
            break;
        }
    }
    SC::StringSpan token = SC::HttpStringIterator::fromIterators(start, it, value.getEncoding());
    if (not SC::HttpStringIterator::equalsIgnoreCase(token, "chunked"))
    {
        return false;
    }
    while (it.match(' ') or it.match('\t'))
    {
        if (not it.stepForward())
        {
            break;
        }
    }
    return it.isAtEnd();
}

static SC::Result scHttpFormatChunkHeader(uint64_t size, SC::Span<char> storage, SC::StringSpan& header)
{
    static constexpr const char HexDigits[] = "0123456789ABCDEF";

    if (storage.sizeInBytes() < 4)
        return SC::Result::Error(SC::HttpResultCategory, SC::HttpError::ChunkHeaderOutputTooSmall);

    char   reversed[16];
    size_t numDigits = 0;
    do
    {
        reversed[numDigits++] = HexDigits[size & 0xF];
        size >>= 4;
    } while (size > 0 and numDigits < sizeof(reversed));

    if (numDigits + 2 > storage.sizeInBytes())
        return SC::Result::Error(SC::HttpResultCategory, SC::HttpError::ChunkHeaderOutputTooSmall);

    for (size_t idx = 0; idx < numDigits; ++idx)
    {
        storage[idx] = reversed[numDigits - idx - 1];
    }
    storage[numDigits + 0] = '\r';
    storage[numDigits + 1] = '\n';
    header                 = SC::StringSpan({storage.data(), numDigits + 2}, false, SC::StringEncoding::Ascii);
    return SC::Result(true);
}

static bool scHttpMultipartBoundaryIsSafe(SC::StringSpan value)
{
    for (char current : value.toCharSpan())
    {
        const unsigned char byte = static_cast<unsigned char>(current);
        if (byte <= 0x20 or byte >= 0x7F)
        {
            return false;
        }
    }
    return true;
}

static bool scHttpMultipartQuotedParameterIsSafe(SC::StringSpan value)
{
    for (char current : value.toCharSpan())
    {
        const unsigned char byte = static_cast<unsigned char>(current);
        if (byte < 0x20 or current == '"' or current == '\\')
        {
            return false;
        }
    }
    return true;
}

static bool scHttpHeaderValueIsSafe(SC::StringSpan value)
{
    for (char current : value.toCharSpan())
    {
        const unsigned char byte = static_cast<unsigned char>(current);
        if ((byte < 0x20 and current != '\t') or current == 0x7F)
        {
            return false;
        }
    }
    return true;
}

static bool scHttpHasStorageForClients(SC::size_t available, SC::size_t numClients, SC::size_t perClient)
{
    return perClient == 0 or numClients <= available / perClient;
}
} // namespace

namespace SC
{
StringSpan httpContentEncodingName(HttpContentEncoding encoding)
{
    switch (encoding)
    {
    case HttpContentEncoding::Identity: return "identity";
    case HttpContentEncoding::GZip: return "gzip";
    case HttpContentEncoding::Deflate: return "deflate";
    }
    return {};
}

Result httpContentEncodingFromHeader(StringSpan headerValue, HttpContentEncoding& encoding)
{
    HttpStringIterator it(headerValue);
    while (it.match(' ') or it.match('\t'))
    {
        if (not it.stepForward())
        {
            break;
        }
    }
    const auto start = it;
    while (not it.isAtEnd() and not it.match(' ') and not it.match('\t') and not it.match(','))
    {
        if (not it.stepForward())
        {
            break;
        }
    }
    StringSpan token = HttpStringIterator::fromIterators(start, it, headerValue.getEncoding());
    if (token.isEmpty() or HttpStringIterator::equalsIgnoreCase(token, "identity"))
    {
        encoding = HttpContentEncoding::Identity;
        return Result(true);
    }
    if (HttpStringIterator::equalsIgnoreCase(token, "gzip"))
    {
        encoding = HttpContentEncoding::GZip;
        return Result(true);
    }
    if (HttpStringIterator::equalsIgnoreCase(token, "deflate"))
    {
        encoding = HttpContentEncoding::Deflate;
        return Result(true);
    }
    return Result::Error(HttpResultCategory, HttpError::ContentEncodingUnsupported);
}

//-------------------------------------------------------------------------------------------------------
// HttpMultipartWriter
//-------------------------------------------------------------------------------------------------------
void HttpMultipartWriter::reset()
{
    numParts = 0;
    boundary = {};
    ::memset(boundaryStorage, 0, sizeof(boundaryStorage));
}

Result HttpMultipartWriter::setBoundary(StringSpan boundaryValue)
{
    reset();
    if (boundaryValue.isEmpty())
        return Result::Error(HttpResultCategory, HttpError::MultipartWriterBoundaryEmpty);
    if (boundaryValue.sizeInBytes() >= sizeof(boundaryStorage))
        return Result::Error(HttpResultCategory, HttpError::MultipartBoundaryTooLong);
    if (not scHttpMultipartBoundaryIsSafe(boundaryValue))
        return Result::Error(HttpResultCategory, HttpError::MultipartWriterBoundaryUnsafe);
    ::memcpy(boundaryStorage, boundaryValue.bytesWithoutTerminator(), boundaryValue.sizeInBytes());
    boundary = StringSpan::fromNullTerminated(boundaryStorage, StringEncoding::Ascii);
    return Result(true);
}

Result HttpMultipartWriter::addField(StringSpan fieldName, StringSpan value)
{
    if (boundary.isEmpty())
        return Result::Error(HttpResultCategory, HttpError::MultipartWriterBoundaryMissing);
    if (fieldName.isEmpty())
        return Result::Error(HttpResultCategory, HttpError::MultipartWriterFieldNameEmpty);
    if (not scHttpMultipartQuotedParameterIsSafe(fieldName))
        return Result::Error(HttpResultCategory, HttpError::MultipartWriterFieldNameUnsafe);
    if (numParts >= MaxParts)
        return Result::Error(HttpResultCategory, HttpError::MultipartWriterPartLimitExceeded);
    Part& part       = parts[numParts++];
    part.partName    = fieldName;
    part.fileName    = {};
    part.contentType = {};
    part.body        = value.toCharSpan();
    return Result(true);
}

Result HttpMultipartWriter::addFile(StringSpan fieldName, StringSpan fileName, Span<const char> body,
                                    StringSpan contentType)
{
    if (boundary.isEmpty())
        return Result::Error(HttpResultCategory, HttpError::MultipartWriterBoundaryMissing);
    if (fieldName.isEmpty())
        return Result::Error(HttpResultCategory, HttpError::MultipartWriterFieldNameEmpty);
    if (not scHttpMultipartQuotedParameterIsSafe(fieldName))
        return Result::Error(HttpResultCategory, HttpError::MultipartWriterFieldNameUnsafe);
    if (not fileName.isEmpty() and not scHttpMultipartQuotedParameterIsSafe(fileName))
        return Result::Error(HttpResultCategory, HttpError::MultipartWriterFileNameUnsafe);
    if (not contentType.isEmpty() and not scHttpHeaderValueIsSafe(contentType))
        return Result::Error(HttpResultCategory, HttpError::MultipartWriterContentTypeUnsafe);
    if (numParts >= MaxParts)
        return Result::Error(HttpResultCategory, HttpError::MultipartWriterPartLimitExceeded);
    Part& part       = parts[numParts++];
    part.partName    = fieldName;
    part.fileName    = fileName;
    part.contentType = contentType;
    part.body        = body;
    return Result(true);
}

size_t HttpMultipartWriter::getContentLength() const
{
    size_t total = 0;
    for (size_t idx = 0; idx < numParts; ++idx)
    {
        const Part& part = parts[idx];
        total += 2 + boundary.sizeInBytes() + 2; // --boundary\r\n
        total += sizeof("Content-Disposition: form-data; name=\"") - 1;
        total += part.partName.sizeInBytes();
        total += 1;
        if (part.fileName.sizeInBytes() > 0)
        {
            total += sizeof("; filename=\"") - 1;
            total += part.fileName.sizeInBytes();
            total += 1;
        }
        total += 2;

        if (part.contentType.sizeInBytes() > 0)
        {
            total += sizeof("Content-Type: ") - 1;
            total += part.contentType.sizeInBytes();
            total += 2;
        }
        total += 2;
        total += part.body.sizeInBytes();
        total += 2;
    }
    total += 2 + boundary.sizeInBytes() + 4; // --boundary--\r\n
    return total;
}
//-------------------------------------------------------------------------------------------------------
// HttpConnection
//-------------------------------------------------------------------------------------------------------
HttpConnection::HttpConnection()
{
    // This is needed on Linux so that ReadableSocketStream constructor don't need to be exported
    // in order to be used across plugin boundaries.
}

void HttpConnection::reset()
{
    request.reset();
    response.reset();
    state             = State::Inactive;
    webSocketUpgraded = false;
}

Result HttpConnection::sendBodyCopy(int code, StringSpan body, StringSpan contentType)
{
    AsyncBufferView::ID bufferID;
    if (body.sizeInBytes() > 0)
    {
        Span<char> writableData;
        SC_TRY(buffersPool.requestNewBuffer(body.sizeInBytes(), bufferID, writableData));
        ::memcpy(writableData.data(), body.bytesWithoutTerminator(), body.sizeInBytes());
        buffersPool.setNewBufferSize(bufferID, body.sizeInBytes());
    }
    auto releaseBuffer = MakeDeferred(
        [&]
        {
            if (bufferID.isValid())
            {
                buffersPool.unrefBuffer(bufferID);
            }
        });

    SC_TRY(response.startBody(code, body.sizeInBytes(), contentType));
    SC_TRY(response.sendHeaders());
    if (bufferID.isValid())
    {
        SC_TRY(response.getWritableStream().write(bufferID));
    }
    return response.end();
}

Result HttpConnection::sendTextCopy(int code, StringSpan body)
{
    return sendBodyCopy(code, body, "text/plain; charset=utf-8");
}

Result HttpConnection::sendJsonCopy(int code, StringSpan body) { return sendBodyCopy(code, body, "application/json"); }

void HttpConnectionBase::setTransportStreams(AsyncReadableStream& readable, AsyncWritableStream& writable)
{
    readableTransportStream = &readable;
    writableTransportStream = &writable;
}

void HttpConnectionBase::resetTransportStreams()
{
    readableTransportStream = &readableSocketStream;
    writableTransportStream = &writableSocketStream;
}

void HttpConnectionBase::reset()
{
    (void)pipeline.unpipe();
    readableSocketStream.destroy();
    writableSocketStream.destroy();
    resetTransportStreams();
    if (socket.isValid())
    {
        (void)socket.close();
    }
}

//-------------------------------------------------------------------------------------------------------
// HttpIncomingMessage
//-------------------------------------------------------------------------------------------------------
void HttpIncomingMessage::resetIncoming(HttpParser::Type type, Span<char> memory)
{
    bodyStream.destroy();
    // Subscriptions belong to one message, even when the connection slot is reused.
    bodyStream.eventData  = {};
    bodyStream.eventEnd   = {};
    bodyStream.eventError = {};
    bodyStream.eventClose = {};
    headerMemory          = memory;
    readableStream        = &bodyStream;
    bodyBytesRemaining    = 0;
    bodyFramingKind       = HttpBodyFramingKind::None;
    bodyComplete          = true;
    bodyStreamStarted     = false;
    chunkedState          = ChunkedState::Size;
    chunkedChunkSize      = 0;
    chunkedBytesRemaining = 0;
    chunkedSizeHasDigits  = false;
    parsedHeaders.reset(type, memory);
}

HttpIncomingMessage::BodyStream::BodyStream()
{
    setReadQueue(queue);
    setAutoDestroy(false);
}

Result HttpIncomingMessage::BodyStream::begin(AsyncBuffersPool& buffersPool, Function<Result()>&& callback)
{
    onReadRequest = move(callback);
    return init(buffersPool);
}

bool HttpIncomingMessage::BodyStream::pushBodyData(AsyncBufferView::ID bufferID, size_t sizeInBytes)
{
    return push(bufferID, sizeInBytes);
}

void HttpIncomingMessage::BodyStream::finishBody() { pushEnd(); }

void HttpIncomingMessage::BodyStream::failBody(Result result) { emitError(result); }

Result HttpIncomingMessage::BodyStream::asyncRead()
{
    if (onReadRequest.isValid())
    {
        return onReadRequest();
    }
    return Result(true);
}

Result HttpIncomingMessage::BodyStream::asyncResumeReading()
{
    if (onReadRequest.isValid())
    {
        return onReadRequest();
    }
    return Result(true);
}

bool HttpIncomingMessage::findParserToken(HttpParser::Token token, StringSpan& res) const
{
    return parsedHeaders.findParserToken(token, res);
}

bool HttpIncomingMessage::getHeader(StringSpan headerName, StringSpan& value) const
{
    return parsedHeaders.getHeader(headerName, value);
}

StringSpan HttpIncomingMessage::getVersion() const
{
    StringSpan version;
    (void)findParserToken(HttpParser::Token::Version, version);
    return version;
}

AsyncReadableStream& HttpIncomingMessage::getReadableStream()
{
    SC_HTTP_ASSERT_RELEASE(readableStream != nullptr);
    return *readableStream;
}

const AsyncReadableStream& HttpIncomingMessage::getReadableStream() const
{
    SC_HTTP_ASSERT_RELEASE(readableStream != nullptr);
    return *readableStream;
}

Result HttpIncomingMessage::consumeBodyBytes(size_t bytes)
{
    if (bodyFramingKind != HttpBodyFramingKind::ContentLength)
    {
        return Result(true);
    }
    if (bytes > bodyBytesRemaining)
        return Result::Error(HttpResultCategory, HttpError::BodyExceedsContentLength);
    bodyBytesRemaining -= bytes;
    if (bodyBytesRemaining == 0)
    {
        bodyComplete = true;
    }
    return Result(true);
}

Result HttpIncomingMessage::initBodyStream(AsyncBuffersPool& buffersPool, Function<Result()>&& onReadRequest)
{
    bodyStream.destroy();
    attachReadableStream(bodyStream);
    bodyStreamStarted = false;
    return bodyStream.begin(buffersPool, move(onReadRequest));
}

Result HttpIncomingMessage::startBodyStream()
{
    if (bodyStream.canStart())
    {
        SC_TRY(bodyStream.start());
    }
    else
    {
        bodyStream.resumeReading();
    }
    bodyStreamStarted = true;
    return Result(true);
}

bool HttpIncomingMessage::pushBodyData(AsyncBufferView::ID bufferID, size_t sizeInBytes)
{
    return bodyStream.pushBodyData(bufferID, sizeInBytes);
}

void HttpIncomingMessage::finishBodyStream()
{
    bodyComplete = true;
    bodyStream.finishBody();
}

void HttpIncomingMessage::failBodyStream(Result result)
{
    bodyComplete = false;
    bodyStream.failBody(result);
}

void HttpIncomingMessage::abortBodyStream() { bodyStream.destroy(); }

Result HttpIncomingMessage::prepareBodyStream(AsyncBuffersPool& buffersPool, Function<Result()>&& onReadRequest,
                                              bool allowCloseDelimited)
{
    StringSpan transferEncoding;
    StringSpan contentLengthValue;
    const bool hasTransferEncoding = getHeader("Transfer-Encoding", transferEncoding);
    if (hasTransferEncoding and getHeader("Content-Length", contentLengthValue))
    {
        return Result::Error(HttpResultCategory, HttpError::BodyFramingHeadersConflict);
    }

    if (hasTransferEncoding)
    {
        if (not scHttpTransferEncodingIsChunked(transferEncoding))
        {
            return Result::Error(HttpResultCategory, HttpError::TransferEncodingUnsupported);
        }
        bodyFramingKind       = HttpBodyFramingKind::Chunked;
        bodyBytesRemaining    = 0;
        bodyComplete          = false;
        chunkedState          = ChunkedState::Size;
        chunkedChunkSize      = 0;
        chunkedBytesRemaining = 0;
        chunkedSizeHasDigits  = false;
    }
    else if (getHeader("Content-Length", contentLengthValue))
    {
        bodyFramingKind    = HttpBodyFramingKind::ContentLength;
        bodyBytesRemaining = getParser().contentLength;
        bodyComplete       = (bodyBytesRemaining == 0);
    }
    else if (allowCloseDelimited)
    {
        bodyFramingKind    = HttpBodyFramingKind::CloseDelimited;
        bodyBytesRemaining = 0;
        bodyComplete       = false;
    }
    else
    {
        bodyFramingKind    = HttpBodyFramingKind::None;
        bodyBytesRemaining = 0;
        bodyComplete       = true;
    }

    return initBodyStream(buffersPool, move(onReadRequest));
}

Result HttpIncomingMessage::processBodyData(AsyncReadableStream& sourceStream, AsyncBufferView::ID bufferID,
                                            Span<const char> readData, bool allowTrailingData)
{
    if (bodyFramingKind == HttpBodyFramingKind::None)
    {
        if (readData.sizeInBytes() > 0)
        {
            return Result::Error(HttpResultCategory, HttpError::UnexpectedBodyData);
        }
        return Result(true);
    }

    if (bodyFramingKind == HttpBodyFramingKind::ContentLength or bodyFramingKind == HttpBodyFramingKind::CloseDelimited)
    {
        if (bodyFramingKind == HttpBodyFramingKind::ContentLength and readData.sizeInBytes() > bodyBytesRemaining)
        {
            return Result::Error(HttpResultCategory, HttpError::BodyExceedsContentLength);
        }

        const uint64_t remainingBeforePush = bodyBytesRemaining;
        const bool     shouldContinue      = pushBodyData(bufferID, readData.sizeInBytes());
        if (bodyStream.hasBeenDestroyed())
            return Result(true);
        if (shouldContinue)
        {
            bodyStream.reactivate(true);
        }
        if (bodyFramingKind == HttpBodyFramingKind::ContentLength)
        {
            if (bodyBytesRemaining == remainingBeforePush)
            {
                SC_TRY(consumeBodyBytes(readData.sizeInBytes()));
            }
            else
            {
                if (bodyBytesRemaining + readData.sizeInBytes() != remainingBeforePush)
                    return Result::Error(HttpResultCategory, HttpError::BodyStreamConsumptionMismatch);
            }
        }
        if (not shouldContinue)
        {
            sourceStream.pause();
        }
        return Result(true);
    }

    size_t rawOffset = 0;
    while (rawOffset < readData.sizeInBytes())
    {
        const char current = readData.data()[rawOffset];
        switch (chunkedState)
        {
        case ChunkedState::Size: {
            uint8_t hexValue = 0;
            if (scHttpHexValue(current, hexValue))
            {
                if (chunkedChunkSize > (UINT64_MAX - hexValue) / 16)
                    return Result::Error(HttpResultCategory, HttpError::ChunkSizeOverflow);
                chunkedChunkSize     = chunkedChunkSize * 16 + hexValue;
                chunkedSizeHasDigits = true;
                rawOffset++;
                break;
            }
            if (current == ';')
            {
                if (not chunkedSizeHasDigits)
                    return Result::Error(HttpResultCategory, HttpError::ChunkSizeInvalid);
                chunkedState = ChunkedState::SizeExtension;
                rawOffset++;
                break;
            }
            if (current == '\r')
            {
                if (not chunkedSizeHasDigits)
                    return Result::Error(HttpResultCategory, HttpError::ChunkSizeInvalid);
                chunkedState = ChunkedState::SizeLF;
                rawOffset++;
                break;
            }
            return Result::Error(HttpResultCategory, HttpError::ChunkSizeInvalid);
        }
        case ChunkedState::SizeExtension:
            if (current == '\r')
            {
                chunkedState = ChunkedState::SizeLF;
            }
            rawOffset++;
            break;
        case ChunkedState::SizeLF:
            if (current != '\n')
                return Result::Error(HttpResultCategory, HttpError::ChunkHeaderMalformed);
            rawOffset++;
            if (chunkedChunkSize == 0)
            {
                chunkedState = ChunkedState::TrailerLineStart;
            }
            else
            {
                chunkedBytesRemaining = chunkedChunkSize;
                chunkedChunkSize      = 0;
                chunkedSizeHasDigits  = false;
                chunkedState          = ChunkedState::Data;
            }
            break;
        case ChunkedState::Data: {
            const size_t available = readData.sizeInBytes() - rawOffset;
            const size_t toEmit =
                available < chunkedBytesRemaining ? available : static_cast<size_t>(chunkedBytesRemaining);
            if (toEmit == 0)
            {
                chunkedState = ChunkedState::DataCR;
                break;
            }
            AsyncBufferView::ID childID;
            SC_TRY(sourceStream.getBuffersPool().createChildView(bufferID, rawOffset, toEmit, childID));
            const bool shouldContinue = pushBodyData(childID, toEmit);
            sourceStream.getBuffersPool().unrefBuffer(childID);
            if (bodyStream.hasBeenDestroyed())
                return Result(true);
            if (shouldContinue)
            {
                bodyStream.reactivate(true);
            }
            chunkedBytesRemaining -= toEmit;
            rawOffset += toEmit;
            if (chunkedBytesRemaining == 0)
            {
                chunkedState = ChunkedState::DataCR;
            }
            if (not shouldContinue)
            {
                if (rawOffset < readData.sizeInBytes())
                {
                    AsyncBufferView::ID pendingID;
                    SC_TRY(sourceStream.getBuffersPool().createChildView(
                        bufferID, rawOffset, readData.sizeInBytes() - rawOffset, pendingID));
                    Result queued = sourceStream.unshift(pendingID);
                    sourceStream.getBuffersPool().unrefBuffer(pendingID);
                    SC_TRY(queued);
                }
                sourceStream.pause();
                return Result(true);
            }
            break;
        }
        case ChunkedState::DataCR:
            if (current != '\r')
                return Result::Error(HttpResultCategory, HttpError::ChunkTerminatorMalformed);
            chunkedState = ChunkedState::DataLF;
            rawOffset++;
            break;
        case ChunkedState::DataLF:
            if (current != '\n')
                return Result::Error(HttpResultCategory, HttpError::ChunkTerminatorMalformed);
            chunkedChunkSize     = 0;
            chunkedSizeHasDigits = false;
            chunkedState         = ChunkedState::Size;
            rawOffset++;
            break;
        case ChunkedState::TrailerLineStart:
            if (current == '\r')
            {
                chunkedState = ChunkedState::TrailerEndLF;
                rawOffset++;
                break;
            }
            return Result::Error(HttpResultCategory, HttpError::ChunkTrailersUnsupported);
        case ChunkedState::TrailerEndLF:
            if (current != '\n')
                return Result::Error(HttpResultCategory, HttpError::ChunkTrailerTerminatorMalformed);
            chunkedState = ChunkedState::Finished;
            bodyComplete = true;
            rawOffset++;
            if (rawOffset < readData.sizeInBytes())
            {
                if (allowTrailingData)
                {
                    AsyncBufferView::ID pendingID;
                    SC_TRY(sourceStream.getBuffersPool().createChildView(
                        bufferID, rawOffset, readData.sizeInBytes() - rawOffset, pendingID));
                    Result queued = sourceStream.unshift(pendingID);
                    sourceStream.getBuffersPool().unrefBuffer(pendingID);
                    SC_TRY(queued);
                }
                else
                {
                    return Result::Error(HttpResultCategory, HttpError::PipelinedBodyUnsupported);
                }
            }
            return Result(true);
        case ChunkedState::Finished:
            if (allowTrailingData)
            {
                AsyncBufferView::ID pendingID;
                SC_TRY(sourceStream.getBuffersPool().createChildView(bufferID, rawOffset,
                                                                     readData.sizeInBytes() - rawOffset, pendingID));
                Result queued = sourceStream.unshift(pendingID);
                sourceStream.getBuffersPool().unrefBuffer(pendingID);
                SC_TRY(queued);
                return Result(true);
            }
            return Result::Error(HttpResultCategory, HttpError::PipelinedBodyUnsupported);
        }
    }
    return Result(true);
}

Result HttpIncomingMessage::writeHeaders(const uint32_t maxSize, Span<const char> readData, AsyncReadableStream& stream,
                                         AsyncBufferView::ID bufferID, bool stopAtHeadersEnd,
                                         bool unshiftPendingBodyToStream)
{
    attachReadableStream(stream);
    const auto onParserResult = [&](const HttpParser&) -> Result { return Result(true); };
    SC_TRY(parsedHeaders.writeHeaders(maxSize, readData, stream, bufferID, stopAtHeadersEnd, unshiftPendingBodyToStream,
                                      onParserResult));
    return Result(true);
}

size_t HttpIncomingMessage::getHeadersLength() const { return parsedHeaders.getHeadersLength(); }

bool HttpIncomingMessage::isMultipart() const
{
    StringSpan contentType;
    if (getHeader("Content-Type", contentType))
    {
        return HttpStringIterator::startsWithIgnoreCase(contentType, "multipart/form-data");
    }
    return false;
}

StringSpan HttpIncomingMessage::getBoundary() const
{
    StringSpan contentType;
    if (getHeader("Content-Type", contentType))
    {
        HttpStringIterator it(contentType);
        if (it.advanceUntilMatchesIgnoreCase("boundary="))
        {
            for (size_t i = 0; i < 9; ++i)
                (void)it.stepForward();

            if (it.advanceIfMatches('"'))
            {
                auto start = it;
                while (not it.isAtEnd() and not it.match('"'))
                    (void)it.stepForward();
                return HttpStringIterator::fromIterators(start, it, contentType.getEncoding());
            }

            auto start = it;
            char matched;
            (void)it.advanceUntilMatchesAny({';', ' ', '\r', '\0'}, matched);
            return HttpStringIterator::fromIterators(start, it, contentType.getEncoding());
        }
    }
    return {};
}

//-------------------------------------------------------------------------------------------------------
// HttpRequest
//-------------------------------------------------------------------------------------------------------
void HttpRequest::setHeaderMemory(Span<char> memory)
{
    resetIncoming(HttpParser::Type::Request, memory);
    url = {};
}

void HttpRequest::reset()
{
    resetIncoming(HttpParser::Type::Request, headerMemory);
    url = {};
}

Result HttpRequest::writeHeaders(const uint32_t maxSize, Span<const char> readData, AsyncReadableStream& stream,
                                 AsyncBufferView::ID bufferID)
{
    SC_TRY(HttpIncomingMessage::writeHeaders(maxSize, readData, stream, bufferID, false));
    if (not hasReceivedHeaders())
    {
        return Result(true);
    }
    SC_TRY(findParserToken(HttpParser::Token::Url, url));
    setBodyBytesRemaining(getParser().contentLength);
    return Result(true);
}

//-------------------------------------------------------------------------------------------------------
// HttpAsyncClientResponse
//-------------------------------------------------------------------------------------------------------
void HttpAsyncClientResponse::reset(Span<char> memory) { resetIncoming(HttpParser::Type::Response, memory); }

Result HttpAsyncClientResponse::writeHeaders(uint32_t maxHeaderSize, Span<const char> readData,
                                             AsyncReadableStream& stream, AsyncBufferView::ID bufferID)
{
    SC_TRY(HttpIncomingMessage::writeHeaders(maxHeaderSize, readData, stream, bufferID, true, false));
    return Result(true);
}

//-------------------------------------------------------------------------------------------------------
// HttpOutgoingMessage
//-------------------------------------------------------------------------------------------------------
HttpOutgoingMessage::ChunkedWritableStream::ChunkedWritableStream() { setWriteQueue(queue); }

Result HttpOutgoingMessage::ChunkedWritableStream::init(AsyncBuffersPool&    buffersPool,
                                                        AsyncWritableStream& newDestination)
{
    destination         = &newDestination;
    currentBodyBufferID = {};
    currentBodyCallback = {};
    finalChunkStarted   = false;
    finalChunkWritten   = false;
    return AsyncWritableStream::init(buffersPool);
}

Result HttpOutgoingMessage::ChunkedWritableStream::asyncWrite(AsyncBufferView::ID                 bufferID,
                                                              Function<void(AsyncBufferView::ID)> cb)
{
    if (destination == nullptr)
        return Result::Error(HttpResultCategory, HttpError::ChunkedDestinationMissing);

    Span<const char> body;
    SC_TRY(getBuffersPool().getReadableData(bufferID, body));

    StringSpan header;
    SC_TRY(scHttpFormatChunkHeader(static_cast<uint64_t>(body.sizeInBytes()), headerStorage, header));

    currentBodyBufferID = bufferID;
    currentBodyCallback = move(cb);
    getBuffersPool().refBuffer(bufferID);
    return destination->write(AsyncBufferView(header.toCharSpan()),
                              {[this](AsyncBufferView::ID writtenBufferID) { onChunkHeaderWritten(writtenBufferID); }});
}

bool HttpOutgoingMessage::ChunkedWritableStream::canEndWritable()
{
    if (finalChunkWritten)
    {
        return true;
    }
    if (finalChunkStarted)
    {
        return false;
    }

    SC_HTTP_ASSERT_RELEASE(destination != nullptr);
    finalChunkStarted = true;
    Result finalWrite = destination->write(AsyncBufferView("0\r\n\r\n"), {[this](AsyncBufferView::ID writtenBufferID)
                                                                          { onFinalChunkWritten(writtenBufferID); }});
    if (not finalWrite)
    {
        eventError.emit(finalWrite);
        finalChunkWritten = true;
        destination->end();
        return true;
    }
    return false;
}

void HttpOutgoingMessage::ChunkedWritableStream::onChunkHeaderWritten(AsyncBufferView::ID)
{
    SC_HTTP_ASSERT_RELEASE(destination != nullptr);
    Result bodyWrite = destination->write(
        currentBodyBufferID, {[this](AsyncBufferView::ID writtenBufferID) { onChunkBodyWritten(writtenBufferID); }});
    if (not bodyWrite)
    {
        eventError.emit(bodyWrite);
    }
}

void HttpOutgoingMessage::ChunkedWritableStream::onChunkBodyWritten(AsyncBufferView::ID)
{
    SC_HTTP_ASSERT_RELEASE(destination != nullptr);
    Result terminatorWrite =
        destination->write(AsyncBufferView("\r\n"), {[this](AsyncBufferView::ID writtenBufferID)
                                                     { onChunkTerminatorWritten(writtenBufferID); }});
    if (not terminatorWrite)
    {
        eventError.emit(terminatorWrite);
    }
}

void HttpOutgoingMessage::ChunkedWritableStream::onChunkTerminatorWritten(AsyncBufferView::ID)
{
    AsyncBufferView::ID                 savedBufferID = currentBodyBufferID;
    Function<void(AsyncBufferView::ID)> savedCallback = move(currentBodyCallback);
    currentBodyBufferID                               = {};
    currentBodyCallback                               = {};
    getBuffersPool().unrefBuffer(savedBufferID);
    finishedWriting(savedBufferID, move(savedCallback), Result(true));
}

void HttpOutgoingMessage::ChunkedWritableStream::onFinalChunkWritten(AsyncBufferView::ID)
{
    SC_HTTP_ASSERT_RELEASE(destination != nullptr);
    finalChunkWritten = true;
    destination->end();
    resumeWriting();
}

void HttpOutgoingMessage::setHeaderMemory(Span<char> memory)
{
    headerMemory = memory;
    responseHeaders.reset(memory);
}

bool HttpOutgoingMessage::hasHeader(KnownHeader header) const
{
    switch (header)
    {
    case KnownHeader::Connection: return connectionHeaderAdded;
    case KnownHeader::Host: return hostHeaderAdded;
    case KnownHeader::UserAgent: return userAgentHeaderAdded;
    case KnownHeader::ContentLength: return contentLengthAdded;
    case KnownHeader::ContentType: return contentTypeAdded;
    case KnownHeader::TransferEncoding: return transferEncodingAdded;
    case KnownHeader::ContentEncoding: return contentEncodingAdded;
    case KnownHeader::AcceptEncoding: return acceptEncodingAdded;
    }
    return false;
}

Result HttpOutgoingMessage::addHeader(StringSpan headerName, StringSpan headerValue)
{
    if (headersSent)
        return Result::Error(HttpResultCategory, HttpError::HeadersAlreadySent);
    if (responseHeaders.writtenBytes() == 0)
        return Result::Error(HttpResultCategory, HttpError::HeaderStartMissing);

    if (HttpStringIterator::equalsIgnoreCase(headerName, StringSpan("Connection")))
    {
        bool         closeRequested     = false;
        bool         keepAliveRequested = false;
        const char*  data               = headerValue.bytesWithoutTerminator();
        const size_t size               = headerValue.sizeInBytes();
        for (size_t start = 0; start < size;)
        {
            while (start < size and (data[start] == ' ' or data[start] == '\t'))
                start++;
            size_t end = start;
            while (end < size and data[end] != ',')
                end++;
            size_t trimmed = end;
            while (trimmed > start and (data[trimmed - 1] == ' ' or data[trimmed - 1] == '\t'))
                trimmed--;
            StringSpan token({data + start, trimmed - start}, false, StringEncoding::Ascii);
            closeRequested |= HttpStringIterator::equalsIgnoreCase(token, "close");
            keepAliveRequested |= HttpStringIterator::equalsIgnoreCase(token, "keep-alive");
            start = end + 1;
        }
        if (forceDisableKeepAlive and not closeRequested)
            return Result::Error(HttpResultCategory, HttpError::KeepAliveDisabled);
        SC_TRY(responseHeaders.appendHeader(headerName, headerValue, HttpError::HeaderOutputTooSmall));
        if (closeRequested)
            forceDisableKeepAlive = true;
        else if (keepAliveRequested)
            keepAlive = true;
        connectionHeaderAdded = true;
        return Result(true);
    }
    else if (HttpStringIterator::equalsIgnoreCase(headerName, StringSpan("Host")))
    {
        hostHeaderAdded = true;
    }
    else if (HttpStringIterator::equalsIgnoreCase(headerName, StringSpan("User-Agent")))
    {
        userAgentHeaderAdded = true;
    }
    else if (HttpStringIterator::equalsIgnoreCase(headerName, StringSpan("Content-Length")))
    {
        if (contentLengthAdded or transferEncodingAdded or chunkedTransferEncodingEnabled)
            return Result::Error(HttpResultCategory, HttpError::ContentLengthTransferEncodingConflict);
        if (headerValue.isEmpty())
            return Result::Error(HttpResultCategory, HttpError::ParserContentLengthMalformed);
        uint64_t value = 0;
        for (char digit : headerValue.toCharSpan())
        {
            if (digit < '0' or digit > '9' or value > (UINT64_MAX - static_cast<uint64_t>(digit - '0')) / 10)
                return Result::Error(HttpResultCategory, HttpError::ParserContentLengthMalformed);
            value = value * 10 + static_cast<uint64_t>(digit - '0');
        }
        return addContentLength(value);
    }
    else if (HttpStringIterator::equalsIgnoreCase(headerName, StringSpan("Content-Type")))
    {
        contentTypeAdded = true;
    }
    else if (HttpStringIterator::equalsIgnoreCase(headerName, StringSpan("Transfer-Encoding")))
    {
        if (transferEncodingAdded or contentLengthAdded)
            return Result::Error(HttpResultCategory, HttpError::ContentLengthTransferEncodingConflict);
        if (not scHttpTransferEncodingIsChunked(headerValue))
            return Result::Error(HttpResultCategory, HttpError::TransferEncodingUnsupported);
        SC_TRY(responseHeaders.appendHeader(headerName, headerValue, HttpError::HeaderOutputTooSmall));
        transferEncodingAdded = true;
        return Result(true);
    }
    else if (HttpStringIterator::equalsIgnoreCase(headerName, StringSpan("Content-Encoding")))
    {
        contentEncodingAdded = true;
    }
    else if (HttpStringIterator::equalsIgnoreCase(headerName, StringSpan("Accept-Encoding")))
    {
        acceptEncodingAdded = true;
    }

    SC_TRY(responseHeaders.appendHeader(headerName, headerValue, HttpError::HeaderOutputTooSmall));
    return Result(true);
}

Result HttpOutgoingMessage::addContentLength(uint64_t value)
{
    if (headersSent)
        return Result::Error(HttpResultCategory, HttpError::HeadersAlreadySent);
    if (responseHeaders.writtenBytes() == 0)
        return Result::Error(HttpResultCategory, HttpError::HeaderStartMissing);
    if (contentLengthAdded or chunkedTransferEncodingEnabled or transferEncodingAdded)
        return Result::Error(HttpResultCategory, HttpError::ContentLengthTransferEncodingConflict);
    SC_TRY(responseHeaders.appendContentLength(value, HttpError::HeaderOutputTooSmall));
    contentLengthAdded = true;
    return Result(true);
}

Result HttpOutgoingMessage::setChunkedTransferEncoding()
{
    if (headersSent)
        return Result::Error(HttpResultCategory, HttpError::HeadersAlreadySent);
    if (chunkedTransferEncodingEnabled)
    {
        return Result(true);
    }
    if (not transferEncodingAdded)
    {
        SC_TRY(addHeader("Transfer-Encoding", "chunked"));
    }
    chunkedTransferEncodingEnabled = true;
    return Result(true);
}

Result HttpOutgoingMessage::sendHeaders(Function<void(AsyncBufferView::ID)> callback)
{
    if (headersSent)
        return Result::Error(HttpResultCategory, HttpError::HeadersAlreadySent);
    if (responseHeaders.writtenBytes() == 0)
        return Result::Error(HttpResultCategory, HttpError::HeaderStartMissing);
    if ((chunkedTransferEncodingEnabled or transferEncodingAdded) and contentLengthAdded)
        return Result::Error(HttpResultCategory, HttpError::ContentLengthTransferEncodingConflict);

    if (chunkedTransferEncodingEnabled)
    {
        if (destinationStream == nullptr)
            return Result::Error(HttpResultCategory, HttpError::DestinationStreamMissing);
        SC_TRY(chunkedWritableStream.init(destinationStream->getBuffersPool(), *destinationStream));
        writableStream = &chunkedWritableStream;
    }
    else
    {
        writableStream = destinationStream;
    }

    if (not connectionHeaderAdded)
    {
        if (forceDisableKeepAlive or not keepAlive)
        {
            SC_TRY(responseHeaders.appendLiteral("Connection: close\r\n", HttpError::HeaderOutputTooSmall));
        }
        else
        {
            SC_TRY(responseHeaders.appendLiteral("Connection: keep-alive\r\n", HttpError::HeaderOutputTooSmall));
        }
    }
    SC_TRY(responseHeaders.appendLiteral("\r\n", HttpError::HeaderOutputTooSmall));
    SC_TRY(destinationStream->write(responseHeaders.written(), move(callback)));
    headersSent = true;
    return Result(true);
}

void HttpOutgoingMessage::reset()
{
    chunkedWritableStream.destroy();
    headersSent                    = false;
    endCalled                      = false;
    keepAlive                      = true;
    connectionHeaderAdded          = false;
    hostHeaderAdded                = false;
    userAgentHeaderAdded           = false;
    contentLengthAdded             = false;
    contentTypeAdded               = false;
    transferEncodingAdded          = false;
    contentEncodingAdded           = false;
    acceptEncodingAdded            = false;
    chunkedTransferEncodingEnabled = false;
    forceDisableKeepAlive          = false;
    writableStream                 = destinationStream;
    responseHeaders.reset(headerMemory);
}

Result HttpOutgoingMessage::end()
{
    if (not headersSent)
        return Result::Error(HttpResultCategory, HttpError::HeadersNotSent);
    writableStream->end();
    endCalled = true;
    return Result(true);
}

void HttpOutgoingMessage::setKeepAlive(bool value) { keepAlive = value; }

//-------------------------------------------------------------------------------------------------------
// HttpResponse
//-------------------------------------------------------------------------------------------------------
Result HttpResponse::startResponse(int code)
{
    StringSpan reasonPhrase;
    switch (code)
    {
    case 100: reasonPhrase = "Continue"; break;
    case 101: reasonPhrase = "Switching Protocols"; break;
    case 200: reasonPhrase = "OK"; break;
    case 201: reasonPhrase = "Created"; break;
    case 204: reasonPhrase = "No Content"; break;
    case 206: reasonPhrase = "Partial Content"; break;
    case 301: reasonPhrase = "Moved Permanently"; break;
    case 302: reasonPhrase = "Found"; break;
    case 304: reasonPhrase = "Not Modified"; break;
    case 400: reasonPhrase = "Bad Request"; break;
    case 403: reasonPhrase = "Forbidden"; break;
    case 404: reasonPhrase = "Not Found"; break;
    case 405: reasonPhrase = "Method Not Allowed"; break;
    case 413: reasonPhrase = "Payload Too Large"; break;
    case 414: reasonPhrase = "URI Too Long"; break;
    case 416: reasonPhrase = "Range Not Satisfiable"; break;
    case 426: reasonPhrase = "Upgrade Required"; break;
    case 500: reasonPhrase = "Internal Server Error"; break;
    default: return Result::Error(HttpResultCategory, HttpError::ResponseStatusUnsupported);
    }
    return startResponse(code, reasonPhrase);
}

Result HttpResponse::startResponse(int code, StringSpan reasonPhrase)
{
    static constexpr HttpError HeaderSpaceFinished = HttpError::HeaderOutputTooSmall;

    if (headersSent)
        return Result::Error(HttpResultCategory, HttpError::HeadersAlreadySent);
    if (responseHeaders.writtenBytes() != 0)
        return Result::Error(HttpResultCategory, HttpError::MessageStartAlreadyWritten);
    if (code < 100 or code > 999)
        return Result::Error(HttpResultCategory, HttpError::ResponseStatusInvalid);
    if (reasonPhrase.isEmpty())
        return Result::Error(HttpResultCategory, HttpError::ResponseReasonPhraseEmpty);

    for (char current : reasonPhrase.toCharSpan())
    {
        if (current == '\r' or current == '\n')
            return Result::Error(HttpResultCategory, HttpError::ResponseReasonPhraseInvalid);
    }

    char      codeBuffer[4];
    const int len = ::snprintf(codeBuffer, sizeof(codeBuffer), "%d", code);
    if (len != 3)
        return Result::Error(HttpResultCategory, HttpError::ResponseStatusFormattingFailed);

    SC_TRY(responseHeaders.appendLiteral("HTTP/1.1 ", HeaderSpaceFinished));
    SC_TRY(responseHeaders.append({codeBuffer, 3}, HeaderSpaceFinished));
    SC_TRY(responseHeaders.appendLiteral(" ", HeaderSpaceFinished));
    SC_TRY(responseHeaders.append(reasonPhrase, HeaderSpaceFinished));
    SC_TRY(responseHeaders.appendLiteral("\r\n", HeaderSpaceFinished));
    return Result(true);
}

Result HttpResponse::startBody(int code, uint64_t contentLength, StringSpan contentType)
{
    SC_TRY(startResponse(code));
    if (not contentType.isEmpty())
    {
        SC_TRY(addHeader("Content-Type", contentType));
    }
    SC_TRY(addContentLength(contentLength));
    return Result(true);
}

Result HttpResponse::sendBytes(int code, Span<const char> body, StringSpan contentType)
{
    SC_TRY(startBody(code, body.sizeInBytes(), contentType));
    SC_TRY(sendHeaders());
    if (body.sizeInBytes() > 0)
    {
        SC_TRY(getWritableStream().write(AsyncBufferView(body)));
    }
    return end();
}

Result HttpResponse::sendBody(int code, StringSpan body, StringSpan contentType)
{
    return sendBytes(code, body.toCharSpan(), contentType);
}

Result HttpResponse::sendText(int code, StringSpan body) { return sendBody(code, body, "text/plain; charset=utf-8"); }

Result HttpResponse::sendJson(int code, StringSpan body) { return sendBody(code, body, "application/json"); }

Result HttpResponse::sendEmpty(int code)
{
    SC_TRY(startResponse(code));
    SC_TRY(addContentLength(0));
    SC_TRY(sendHeaders());
    return end();
}

Result HttpResponse::sendMethodNotAllowed(StringSpan allow)
{
    SC_TRY(startBody(405, 0));
    SC_TRY(addHeader("Allow", allow));
    SC_TRY(sendHeaders());
    return end();
}

Result HttpResponse::sendRedirect(int code, StringSpan location)
{
    if (code < 300 or code > 399)
        return Result::Error(HttpResultCategory, HttpError::RedirectStatusInvalid);
    if (location.isEmpty())
        return Result::Error(HttpResultCategory, HttpError::RedirectLocationEmpty);
    SC_TRY(startBody(code, 0));
    SC_TRY(addHeader("Location", location));
    SC_TRY(sendHeaders());
    return end();
}

void HttpResponse::grabUnusedHeaderMemory(HttpRequest& request) { setHeaderMemory(request.getUnusedHeaderMemory()); }

//-------------------------------------------------------------------------------------------------------
// HttpAsyncClientRequest
//-------------------------------------------------------------------------------------------------------
void HttpAsyncClientRequest::reset()
{
    HttpOutgoingMessage::reset();
    method                      = HttpParser::Method::HttpGET;
    url                         = {};
    bodyStream                  = nullptr;
    bodyTransform               = nullptr;
    bodyType                    = BodyType::None;
    bodySpan                    = {};
    contentLength               = 0;
    contentEncoding             = HttpContentEncoding::Identity;
    multipartWriter             = nullptr;
    defaultHost                 = {};
    userHeadersSentCallback     = {};
    internalHeadersSentCallback = {};
}

Result HttpAsyncClientRequest::startRequest(HttpParser::Method value, StringSpan valueURL)
{
    static constexpr HttpError HeaderSpaceFinished = HttpError::HeaderOutputTooSmall;

    if (headersSent)
        return Result::Error(HttpResultCategory, HttpError::HeadersAlreadySent);
    if (responseHeaders.writtenBytes() != 0)
        return Result::Error(HttpResultCategory, HttpError::MessageStartAlreadyWritten);

    method = value;
    url    = valueURL.sizeInBytes() > 0 ? valueURL : StringSpan("/");

    switch (method)
    {
    case HttpParser::Method::HttpGET: SC_TRY(responseHeaders.appendLiteral("GET ", HeaderSpaceFinished)); break;
    case HttpParser::Method::HttpHEAD: SC_TRY(responseHeaders.appendLiteral("HEAD ", HeaderSpaceFinished)); break;
    case HttpParser::Method::HttpPUT: SC_TRY(responseHeaders.appendLiteral("PUT ", HeaderSpaceFinished)); break;
    case HttpParser::Method::HttpPOST: SC_TRY(responseHeaders.appendLiteral("POST ", HeaderSpaceFinished)); break;
    case HttpParser::Method::HttpPATCH: SC_TRY(responseHeaders.appendLiteral("PATCH ", HeaderSpaceFinished)); break;
    case HttpParser::Method::HttpDELETE: SC_TRY(responseHeaders.appendLiteral("DELETE ", HeaderSpaceFinished)); break;
    case HttpParser::Method::HttpOPTIONS: SC_TRY(responseHeaders.appendLiteral("OPTIONS ", HeaderSpaceFinished)); break;
    }

    SC_TRY(responseHeaders.append(url, HeaderSpaceFinished));
    SC_TRY(responseHeaders.appendLiteral(" HTTP/1.1\r\n", HeaderSpaceFinished));
    return Result(true);
}

Result HttpAsyncClientRequest::setExpectedBodyLength(uint64_t value)
{
    bodyType                       = value > 0 ? BodyType::Manual : BodyType::None;
    bodySpan                       = {};
    bodyStream                     = nullptr;
    bodyTransform                  = nullptr;
    multipartWriter                = nullptr;
    contentLength                  = value;
    contentEncoding                = HttpContentEncoding::Identity;
    chunkedTransferEncodingEnabled = false;
    return Result(true);
}

Result HttpAsyncClientRequest::setBody(Span<const char> value)
{
    bodyType                       = BodyType::Span;
    bodySpan                       = value;
    bodyStream                     = nullptr;
    bodyTransform                  = nullptr;
    contentLength                  = value.sizeInBytes();
    contentEncoding                = HttpContentEncoding::Identity;
    multipartWriter                = nullptr;
    chunkedTransferEncodingEnabled = false;
    return Result(true);
}

Result HttpAsyncClientRequest::setBody(AsyncReadableStream& stream)
{
    bodyType        = BodyType::Stream;
    bodySpan        = {};
    bodyStream      = &stream;
    bodyTransform   = nullptr;
    contentLength   = 0;
    contentEncoding = HttpContentEncoding::Identity;
    multipartWriter = nullptr;
    return setChunkedTransferEncoding();
}

void HttpAsyncClientRequest::setBody(AsyncReadableStream& stream, uint64_t contentLengthValue)
{
    bodyType                       = BodyType::Stream;
    bodySpan                       = {};
    bodyStream                     = &stream;
    bodyTransform                  = nullptr;
    contentLength                  = contentLengthValue;
    contentEncoding                = HttpContentEncoding::Identity;
    multipartWriter                = nullptr;
    chunkedTransferEncodingEnabled = false;
}

Result HttpAsyncClientRequest::setCompressedBody(AsyncReadableStream& stream, SyncZLibTransformStream& compressor,
                                                 HttpContentEncoding encoding)
{
    if (encoding != HttpContentEncoding::GZip and encoding != HttpContentEncoding::Deflate)
        return Result::Error(HttpResultCategory, HttpError::CompressedBodyEncodingInvalid);

    bodyType        = BodyType::Stream;
    bodySpan        = {};
    bodyStream      = &stream;
    bodyTransform   = &compressor;
    contentLength   = 0;
    contentEncoding = encoding;
    multipartWriter = nullptr;

    const ZLibStream::Algorithm algorithm =
        encoding == HttpContentEncoding::GZip ? ZLibStream::CompressGZip : ZLibStream::CompressDeflate;
    SC_TRY(compressor.stream.init(algorithm));
    SC_TRY(HttpOutgoingMessage::addHeader("Content-Encoding", httpContentEncodingName(encoding)));
    return setChunkedTransferEncoding();
}

void HttpAsyncClientRequest::setMultipart(HttpMultipartWriter& value)
{
    bodyType                       = BodyType::Multipart;
    bodySpan                       = {};
    bodyStream                     = nullptr;
    bodyTransform                  = nullptr;
    multipartWriter                = &value;
    contentLength                  = value.getContentLength();
    contentEncoding                = HttpContentEncoding::Identity;
    chunkedTransferEncodingEnabled = false;
}

Result HttpAsyncClientRequest::sendHeaders(Function<void(AsyncBufferView::ID)> callback)
{
    static constexpr HttpError HeaderSpaceFinished = HttpError::HeaderOutputTooSmall;

    if (not hasHeader(KnownHeader::UserAgent))
    {
        SC_TRY(HttpOutgoingMessage::addHeader("User-Agent", "SC"));
    }
    if (defaultHost.sizeInBytes() > 0 and not hasHeader(KnownHeader::Host))
    {
        SC_TRY(HttpOutgoingMessage::addHeader("Host", defaultHost));
    }
    if (bodyType == BodyType::Multipart and not hasHeader(KnownHeader::ContentType))
    {
        if (multipartWriter == nullptr)
            return Result::Error(HttpResultCategory, HttpError::MultipartWriterMissing);
        if (multipartWriter->getBoundary().isEmpty())
            return Result::Error(HttpResultCategory, HttpError::MultipartWriterBoundaryMissing);
        SC_TRY(responseHeaders.appendLiteral("Content-Type: multipart/form-data; boundary=", HeaderSpaceFinished));
        SC_TRY(responseHeaders.append(multipartWriter->getBoundary(), HeaderSpaceFinished));
        SC_TRY(responseHeaders.appendLiteral("\r\n", HeaderSpaceFinished));
        contentTypeAdded = true;
    }

    const bool hasBody = bodyType != BodyType::None;
    if (hasBody and not chunkedTransferEncodingEnabled and not hasHeader(KnownHeader::ContentLength))
    {
        SC_TRY(responseHeaders.appendContentLength(contentLength, HeaderSpaceFinished));
        contentLengthAdded = true;
    }

    userHeadersSentCallback = move(callback);
    if (userHeadersSentCallback.isValid() or internalHeadersSentCallback.isValid())
    {
        return HttpOutgoingMessage::sendHeaders({[this](AsyncBufferView::ID bufferID)
                                                 {
                                                     if (userHeadersSentCallback.isValid())
                                                     {
                                                         userHeadersSentCallback(bufferID);
                                                     }
                                                     if (internalHeadersSentCallback.isValid())
                                                     {
                                                         internalHeadersSentCallback(bufferID);
                                                     }
                                                 }});
    }
    return HttpOutgoingMessage::sendHeaders();
}

//-------------------------------------------------------------------------------------------------------
// HttpConnectionsPool
//-------------------------------------------------------------------------------------------------------
Result HttpConnectionsPool::init(SpanWithStride<HttpConnection> connectionsStorage)
{
    if (numConnections != 0)
        return Result::Error(HttpResultCategory, HttpError::PoolActiveConnectionsRemain);
    for (size_t idx = 0; idx < connectionsStorage.sizeInElements(); ++idx)
    {
        HttpConnection& connection = connectionsStorage[idx];
        if (connection.getHeaderMemory().sizeInBytes() == 0)
        {
            return Result::Error(HttpResultCategory, HttpError::PoolHeaderStorageEmpty);
        }
    }

    connections = connectionsStorage;
    return Result(true);
}

Result HttpConnectionsPool::close()
{
    if (numConnections != 0)
        return Result::Error(HttpResultCategory, HttpError::PoolActiveConnectionsRemain);
    connections = {};
    return Result(true);
}

bool HttpConnectionsPool::activateNew(HttpConnection::ID& connectionID)
{
    for (size_t idx = 0; idx < connections.sizeInElements(); ++idx)
    {
        HttpConnection& connection = connections[idx];
        if (connection.state == HttpConnection::State::Inactive and activate(connection, connectionID))
        {
            return true;
        }
    }
    return false;
}

bool HttpConnectionsPool::activate(HttpConnection& connection, HttpConnection::ID& connectionID)
{
    size_t idx = 0;
    while (idx < connections.sizeInElements() and &connections[idx] != &connection)
    {
        idx += 1;
    }
    if (idx == connections.sizeInElements() or connection.state != HttpConnection::State::Inactive)
    {
        return false;
    }

    connection.state        = HttpConnection::State::Active;
    connectionID.index      = idx;
    connection.connectionID = connectionID;

    if (idx > highestActiveConnection)
    {
        highestActiveConnection = idx;
    }
    connection.request.setHeaderMemory(connection.getHeaderMemory());
    connection.response.setHeaderMemory(connection.getHeaderMemory());
    numConnections++;
    if (numConnections == connections.sizeInElements())
    {
        // Avoid deadlock by force disabling keep-alive if this is the last connection.
        connection.response.forceDisableKeepAlive = true;
    }
    return true;
}

bool HttpConnectionsPool::deactivate(HttpConnection::ID connectionID)
{
    HttpConnection& connection = connections[connectionID.index];
    if (connection.state == HttpConnection::State::Inactive)
    {
        return false;
    }

    connection.reset();
    numConnections--;

    if (numConnections == 0)
    {
        highestActiveConnection = 0;
    }
    else if (connectionID.index == highestActiveConnection)
    {
        while (highestActiveConnection > 0 and
               connections[highestActiveConnection].state == HttpConnection::State::Inactive)
        {
            highestActiveConnection--;
        }
    }
    return true;
}

Result HttpConnectionsPool::Memory::assignTo(HttpConnectionsPool::Configuration conf,
                                             SpanWithStride<HttpConnection>     connectionsSpan)
{
    const size_t numClients = connectionsSpan.sizeInElements();
    if (numClients > 0 and conf.readQueueSize == 0)
        return Result::Error(HttpResultCategory, HttpError::PoolReadQueueConfigurationInvalid);
    if (numClients > 0 and conf.buffersQueueSize < conf.readQueueSize)
        return Result::Error(HttpResultCategory, HttpError::PoolBufferQueueConfigurationInvalid);
    if (not scHttpHasStorageForClients(allReadQueue.sizeInElements(), numClients, conf.readQueueSize))
        return Result::Error(HttpResultCategory, HttpError::PoolReadQueueStorageTooSmall);
    if (not scHttpHasStorageForClients(allWriteQueue.sizeInElements(), numClients, conf.writeQueueSize))
        return Result::Error(HttpResultCategory, HttpError::PoolWriteQueueStorageTooSmall);
    if (not scHttpHasStorageForClients(allBuffers.sizeInElements(), numClients, conf.buffersQueueSize))
        return Result::Error(HttpResultCategory, HttpError::PoolBufferQueueStorageTooSmall);
    if (not scHttpHasStorageForClients(allHeaders.sizeInElements(), numClients, conf.headerBytesLength))
        return Result::Error(HttpResultCategory, HttpError::PoolHeaderStorageTooSmall);
    if (not scHttpHasStorageForClients(allStreams.sizeInElements(), numClients, conf.streamBytesLength))
        return Result::Error(HttpResultCategory, HttpError::PoolStreamStorageTooSmall);
    for (size_t idx = 0; idx < numClients; ++idx)
    {
        HttpConnection& connection = connectionsSpan[idx];

        const size_t NumSlices   = conf.readQueueSize;
        const size_t SliceLength = conf.streamBytesLength / NumSlices;

        Span<AsyncBufferView> buffers;
        SC_TRY(allBuffers.sliceStartLength(idx * conf.buffersQueueSize, conf.buffersQueueSize, buffers));
        Span<char> streamStorage;
        SC_TRY(allStreams.sliceStartLength(idx * conf.streamBytesLength, conf.streamBytesLength, streamStorage));
        for (size_t sliceIdx = 0; sliceIdx < NumSlices; ++sliceIdx)
        {
            Span<char> slice;
            SC_TRY(streamStorage.sliceStartLength(sliceIdx * SliceLength, SliceLength, slice));
            buffers[sliceIdx] = slice;
            buffers[sliceIdx].setReusable(true);
        }
        connection.buffersPool.setBuffers(buffers);
        Span<char> headerStorage;
        SC_TRY(allHeaders.sliceStartLength(idx * conf.headerBytesLength, conf.headerBytesLength, headerStorage));
        connection.setHeaderMemory(headerStorage);
        Span<AsyncReadableStream::Request> readQueue;
        SC_TRY(allReadQueue.sliceStartLength(idx * conf.readQueueSize, conf.readQueueSize, readQueue));
        Span<AsyncWritableStream::Request> writeQueue;
        SC_TRY(allWriteQueue.sliceStartLength(idx * conf.writeQueueSize, conf.writeQueueSize, writeQueue));
        connection.readableSocketStream.setReadQueue(readQueue);
        connection.writableSocketStream.setWriteQueue(writeQueue);
    }
    return Result(true);
}
} // namespace SC

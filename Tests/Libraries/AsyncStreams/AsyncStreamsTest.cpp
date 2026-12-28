
// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#include "Libraries/AsyncStreams/AsyncStreams.h"
#include "Libraries/Async/Async.h"
#include "Libraries/AsyncStreams/AsyncStreamsErrorFormatter.h"
#include "Libraries/Containers/Vector.h"
#include "Libraries/FileSystem/FileSystem.h"
#include "Libraries/Memory/Buffer.h"
#include "Libraries/Memory/String.h"
#include "Libraries/Strings/Path.h"
#include "Libraries/Strings/StringBuilder.h"
#include "Libraries/Testing/Testing.h"
#include "Libraries/Time/Time.h"
#include <memory.h> // memcmp
#include <string.h> // strlen

namespace SC
{
struct AsyncStreamsTest;
} // namespace SC

struct SC::AsyncStreamsTest : public SC::TestCase
{
    int  memberCalls = 0;
    void funcCallback(int value)
    {
        SC_TEST_EXPECT(value == 1);
        memberCalls++;
    }

    AsyncStreamsTest(SC::TestReport& report) : TestCase(report, "AsyncStreamsTest")
    {
        if (test_section("Event"))
        {
            event();
        }
        if (test_section("CircularQueue"))
        {
            circularQueue();
        }
        if (test_section("readableSyncStream"))
        {
            readableSyncStream();
        }
        if (test_section("readableAsyncStream"))
        {
            readableAsyncStream();
        }
        if (test_section("writableStream"))
        {
            writableStream();
        }
        if (test_section("createChildView"))
        {
            createChildView();
        }
        if (test_section("buffer pool errors"))
        {
            bufferPoolErrors();
        }
        if (test_section("readable errors"))
        {
            readableErrors();
        }
        if (test_section("writable errors"))
        {
            writableErrors();
        }
        if (test_section("pipeline errors"))
        {
            pipelineErrors();
        }
        if (test_section("transform finalize error"))
        {
            transformFinalizeError();
        }
        if (test_section("unshift"))
        {
            unshift();
        }
        if (test_section("pipeline backpressure sync source"))
        {
            pipelineBackpressureSyncSource();
        }
        if (test_section("pipeline backpressure async source"))
        {
            pipelineBackpressureAsyncSource();
        }
    }

    void event();
    void circularQueue();
    void readableSyncStream();
    void readableAsyncStream();
    void writableStream();
    void createChildView();
    void bufferPoolErrors();
    void readableErrors();
    void writableErrors();
    void pipelineErrors();
    void transformFinalizeError();
    void unshift();
    void pipelineBackpressureSyncSource();
    void pipelineBackpressureAsyncSource();
};

void SC::AsyncStreamsTest::circularQueue()
{
    int                buffer[3];
    CircularQueue<int> circularBuffer = {buffer};

    SC_TEST_EXPECT(circularBuffer.isEmpty());
    SC_TEST_EXPECT(circularBuffer.pushBack(1));
    SC_TEST_EXPECT(circularBuffer.pushBack(2));
    // Can only use up to N-1 (3-1 == 2) slots
    SC_TEST_EXPECT(not circularBuffer.pushBack(3));
    int res;
    SC_TEST_EXPECT(circularBuffer.popFront(res));
    SC_TEST_EXPECT(res == 1);
    SC_TEST_EXPECT(circularBuffer.pushBack(3));
    SC_TEST_EXPECT(not circularBuffer.pushFront(res));
    SC_TEST_EXPECT(circularBuffer.popFront(res));
    SC_TEST_EXPECT(res == 2);
    res = 4;
    SC_TEST_EXPECT(circularBuffer.pushFront(res));
    res = 0;
    SC_TEST_EXPECT(circularBuffer.popFront(res));
    SC_TEST_EXPECT(res == 4);
    SC_TEST_EXPECT(circularBuffer.popFront(res));
    SC_TEST_EXPECT(res == 3);
    SC_TEST_EXPECT(not circularBuffer.popFront(res));
    SC_TEST_EXPECT(circularBuffer.isEmpty());
}

void SC::AsyncStreamsTest::event()
{
    Event<2, int> event;
    SC_TEST_EXPECT((event.addListener<AsyncStreamsTest, &AsyncStreamsTest::funcCallback>(*this)));
    event.emit(1);
    SC_TEST_EXPECT(memberCalls == 1); // +1
    SC_TEST_EXPECT((event.removeListener<AsyncStreamsTest, &AsyncStreamsTest::funcCallback>(*this)));
    event.emit(1);
    SC_TEST_EXPECT(memberCalls == 1); // +0
    int value = 1;
    SC_TEST_EXPECT((event.addListener<AsyncStreamsTest, &AsyncStreamsTest::funcCallback>(*this)));
    event.emit(value);
    SC_TEST_EXPECT(memberCalls == 2); // +1
    SC_TEST_EXPECT((event.removeAllListenersBoundTo(*this)));
    event.emit(value);
    SC_TEST_EXPECT(memberCalls == 2); // +0
    SC_TEST_EXPECT((event.addListener<AsyncStreamsTest, &AsyncStreamsTest::funcCallback>(*this)));
    event.emit(move(value));
    SC_TEST_EXPECT(memberCalls == 3); // +1
    int  lambdaCalls = 0;
    auto lambda      = [this, &lambdaCalls](int param)
    {
        SC_TEST_EXPECT(param == 1);
        lambdaCalls++;
    };
    SC_TEST_EXPECT(event.addListener(lambda));
    event.emit(1);
    SC_TEST_EXPECT(memberCalls == 4); // +1
    SC_TEST_EXPECT(lambdaCalls == 1); // +1
    SC_TEST_EXPECT((event.removeListener<AsyncStreamsTest, &AsyncStreamsTest::funcCallback>(*this)));
    event.emit(1);
    SC_TEST_EXPECT(memberCalls == 4); // +0
    SC_TEST_EXPECT(lambdaCalls == 2); // +1
    SC_TEST_EXPECT(event.removeListener(lambda));
    event.emit(1);
    SC_TEST_EXPECT(memberCalls == 4); // +0
    SC_TEST_EXPECT(lambdaCalls == 2); // +0
}

void SC::AsyncStreamsTest::readableSyncStream()
{
    // Create a pool of byte buffers slicing a single HeapBuffer in multiple AsyncBufferView(s)
    constexpr size_t numberOfBuffers = 2;
    constexpr size_t bufferBytesSize = sizeof(size_t);
    AsyncBufferView  buffers[numberOfBuffers];
    Buffer           buffer;
    SC_TEST_EXPECT(buffer.resizeWithoutInitializing(bufferBytesSize * numberOfBuffers));
    for (size_t idx = 0; idx < numberOfBuffers; ++idx)
    {
        Span<char> writableData;
        SC_TEST_EXPECT(buffer.toSpan().sliceStartLength(idx * bufferBytesSize, bufferBytesSize, writableData));
        buffers[idx] = writableData;
        buffers[idx].setReusable(true);
    }
    AsyncBuffersPool pool;
    pool.setBuffers(buffers);

    struct TestReadableStream : public AsyncReadableStream
    {
        size_t         idx = 0;
        size_t         max = 100;
        Vector<size_t> indices;

        virtual Result asyncRead() override
        {

            if (idx < max)
            {
                AsyncBufferView::ID bufferID;
                Span<char>          data;
                if (getBufferOrPause(sizeof(idx), bufferID, data))
                {
                    memcpy(data.data(), &idx, sizeof(idx));
                    SC_TRY(push(bufferID, sizeof(idx)));
                    getBuffersPool().unrefBuffer(bufferID);
                    idx += 1;
                    reactivate(true);
                }
            }
            else
            {
                pushEnd();
            }
            return Result(true);
        }
    };
    TestReadableStream           readable;
    AsyncReadableStream::Request requests[numberOfBuffers + 1]; // Only N-1 slots will be used
    readable.setReadQueue(requests);
    SC_TEST_EXPECT(readable.init(pool));

    (void)readable.eventError.addListener([this](Result res) { SC_TEST_EXPECT(res); });

    // Listen to data events and put all data back into indices array
    (void)readable.eventData.addListener(
        [this, &readable](AsyncBufferView::ID bufferID)
        {
            Span<char> data;
            SC_TEST_EXPECT(readable.getBuffersPool().getWritableData(bufferID, data));

            if (not data.empty())
            {
                size_t idx = 0;
                memcpy(&idx, data.data(), data.sizeInBytes());
                (void)readable.indices.push_back(idx);
            }
        });
    SC_TEST_EXPECT(readable.start());
    SC_TEST_EXPECT(readable.isEnded());
    SC_TEST_EXPECT(readable.indices.size() == 100);
    bool valuesAreOk = true;
    for (size_t idx = 0; idx < readable.max; ++idx)
    {
        valuesAreOk &= readable.indices[idx] == idx;
    }
    SC_TEST_EXPECT(valuesAreOk);
}

void SC::AsyncStreamsTest::readableAsyncStream()
{
    // Create a pool of byte buffers slicing a single Buffer in multiple AsyncBufferView(s)
    constexpr size_t numberOfBuffers = 2;
    constexpr size_t bufferBytesSize = sizeof(size_t);
    AsyncBufferView  buffers[numberOfBuffers];
    Buffer           buffer;
    SC_TEST_EXPECT(buffer.resizeWithoutInitializing(bufferBytesSize * numberOfBuffers));
    for (size_t idx = 0; idx < numberOfBuffers; ++idx)
    {
        Span<char> writableData;
        SC_TEST_EXPECT(buffer.toSpan().sliceStartLength(idx * bufferBytesSize, bufferBytesSize, writableData));
        buffers[idx] = writableData;
        buffers[idx].setReusable(true);
    }
    AsyncBuffersPool pool;
    pool.setBuffers(buffers);

    AsyncEventLoop   loop;
    AsyncLoopTimeout timeout;

    struct TestReadableStream : public AsyncReadableStream
    {
        AsyncEventLoop*   eventLoop;
        AsyncLoopTimeout* timeout;
        size_t            idx = 0;
        size_t            max = 100;
        Vector<size_t>    indices;

        virtual Result asyncRead() override
        {
            if (idx < max)
            {
                Result res = timeout->start(*eventLoop, Time::Milliseconds(1));
                if (not res)
                {
                    emitError(res);
                }
            }
            else
            {
                pushEnd();
            }
            return Result(true);
        }
    };

    TestReadableStream           readable;
    AsyncReadableStream::Request requests[numberOfBuffers + 1]; // Only N-1 slots will be used
    readable.setReadQueue(requests);
    readable.eventLoop = &loop;
    readable.timeout   = &timeout;
    SC_TEST_EXPECT(readable.init(pool));

    SC_TEST_EXPECT(loop.create());
    timeout.callback = [this, &readable](AsyncLoopTimeout::Result&)
    {
        AsyncBufferView::ID bufferID;
        Span<char>          data;
        if (readable.getBufferOrPause(sizeof(readable.idx), bufferID, data))
        {
            memcpy(data.data(), &readable.idx, sizeof(readable.idx));
            SC_TEST_EXPECT(readable.push(bufferID, sizeof(readable.idx)));
            readable.getBuffersPool().unrefBuffer(bufferID);
            readable.idx += 1;
            readable.reactivate(true);
        }
    };

    // Listen to data events and put all data back into indices array
    (void)readable.eventData.addListener(
        [this, &readable](AsyncBufferView::ID bufferID)
        {
            Span<char> data;
            SC_TEST_EXPECT(readable.getBuffersPool().getWritableData(bufferID, data));

            if (not data.empty())
            {
                size_t idx = 0;
                memcpy(&idx, data.data(), data.sizeInBytes());
                (void)readable.indices.push_back(idx);
            }
        });

    SC_TEST_EXPECT(readable.start());
    SC_TEST_EXPECT(not readable.isEnded());
    SC_TEST_EXPECT(loop.run());
    SC_TEST_EXPECT(readable.isEnded());

    // Check that indices array contains what we expect
    SC_TEST_EXPECT(readable.indices.size() == 100);
    bool valuesAreOk = true;
    for (size_t idx = 0; idx < readable.max; ++idx)
    {
        valuesAreOk &= readable.indices[idx] == idx;
    }
    SC_TEST_EXPECT(valuesAreOk);
}

void SC::AsyncStreamsTest::writableStream()
{
    constexpr size_t numberOfBuffers = 2;
    AsyncBufferView  bufferViews[numberOfBuffers]; // Empty BufferViews (to be filled with ReadOnly ones)
    AsyncBuffersPool pool;
    pool.setBuffers(bufferViews);

    struct TestWritableStream : public AsyncWritableStream
    {
        size_t numAsyncWrites = 0;
        String concatenated;

        AsyncBufferView::ID bufferID;

        virtual Result asyncWrite(AsyncBufferView::ID incomingBufferID, Function<void(AsyncBufferView::ID)> cb) override
        {
            (void)cb;
            numAsyncWrites++;
            Span<const char> data;
            SC_TRY(getBuffersPool().getReadableData(incomingBufferID, data));
            StringView sv(data, false, StringEncoding::Ascii);
            SC_TRY(StringBuilder::createForAppendingTo(concatenated).append(sv));
            bufferID = incomingBufferID;
            return Result(true);
        }
    };
    TestWritableStream           writable;
    AsyncWritableStream::Request writeRequestsQueue[numberOfBuffers + 1]; // Only N-1 slots will be used
    writable.setWriteQueue(writeRequestsQueue);
    SC_TEST_EXPECT(writable.init(pool));
    (void)writable.eventError.addListener([this](Result res) { SC_TEST_EXPECT(res); });

    int numDrain = 0;
    (void)writable.eventDrain.addListener([&numDrain] { numDrain++; });

    // When passing String(...) the writable takes ownership of the String destroying it after the write
    SC_TEST_EXPECT(writable.write(String("1"))); // Executes asyncWrites and queue slot is freed immediately
    SC_TEST_EXPECT(writable.numAsyncWrites == 1);
    SC_TEST_EXPECT(writable.write("2"));         // queued, uses first write slot
    SC_TEST_EXPECT(writable.write(String("3"))); // queued, uses second write slot
    SC_TEST_EXPECT(not writable.write("4"));     // no more write queue slots
    SC_TEST_EXPECT(writable.numAsyncWrites == 1);
    writable.finishedWriting(writable.bufferID, {}, Result(true)); // writes 2
    SC_TEST_EXPECT(writable.concatenated == "12");
    SC_TEST_EXPECT(numDrain == 0);
    SC_TEST_EXPECT(writable.numAsyncWrites == 2);
    SC_TEST_EXPECT(writable.write("4"));
    SC_TEST_EXPECT(writable.numAsyncWrites == 2);
    SC_TEST_EXPECT(not writable.write(String("5")));
    writable.finishedWriting(writable.bufferID, {}, Result(true)); // writes 3
    SC_TEST_EXPECT(writable.concatenated == "123");
    SC_TEST_EXPECT(numDrain == 0);
    writable.finishedWriting(writable.bufferID, {}, Result(true)); // writes 4
    SC_TEST_EXPECT(writable.concatenated == "1234");
    SC_TEST_EXPECT(numDrain == 0);
    writable.finishedWriting(writable.bufferID, {}, Result(true)); // writes nothing
    SC_TEST_EXPECT(writable.concatenated == "1234");
    SC_TEST_EXPECT(numDrain == 1);
    SC_TEST_EXPECT(writable.numAsyncWrites == 4);
    SC_TEST_EXPECT(writable.write("5"));
    SC_TEST_EXPECT(writable.numAsyncWrites == 5);
    SC_TEST_EXPECT(writable.write(String("6")));
    SC_TEST_EXPECT(writable.numAsyncWrites == 5);
    SC_TEST_EXPECT(writable.write("7"));
    SC_TEST_EXPECT(not writable.write(String("8")));
    writable.finishedWriting(writable.bufferID, {}, Result(true));
    SC_TEST_EXPECT(writable.concatenated == "123456");
    SC_TEST_EXPECT(writable.numAsyncWrites == 6);
    SC_TEST_EXPECT(numDrain == 1);
    writable.finishedWriting(writable.bufferID, {}, Result(true));
    SC_TEST_EXPECT(writable.concatenated == "1234567");
    SC_TEST_EXPECT(numDrain == 1);
    SC_TEST_EXPECT(writable.numAsyncWrites == 7);
    writable.finishedWriting(writable.bufferID, {}, Result(true));
    SC_TEST_EXPECT(writable.concatenated == "1234567");
    SC_TEST_EXPECT(numDrain == 2);
    SC_TEST_EXPECT(writable.numAsyncWrites == 7);
    writable.end();
    SC_TEST_EXPECT(writable.concatenated == "1234567");

    struct DeferredEndWritable : public AsyncWritableStream
    {
        bool allowEnd = false;

        virtual Result asyncWrite(AsyncBufferView::ID, Function<void(AsyncBufferView::ID)>) override
        {
            return Result(false);
        }

        virtual bool canEndWritable() override { return allowEnd; }
    } deferred;

    AsyncWritableStream::Request deferredRequests[2];
    deferred.setWriteQueue(deferredRequests);
    deferred.setAutoDestroy(false);
    SC_TEST_EXPECT(deferred.init(pool));

    int finishEvents = 0;
    SC_TEST_EXPECT(deferred.eventFinish.addListener([&finishEvents] { finishEvents++; }));
    deferred.end();
    SC_TEST_EXPECT(finishEvents == 0);
    deferred.allowEnd = true;
    deferred.resumeWriting();
    SC_TEST_EXPECT(finishEvents == 1);
    deferred.resumeWriting();
    SC_TEST_EXPECT(finishEvents == 1);
    deferred.destroy();
}

void SC::AsyncStreamsTest::createChildView()
{
    constexpr size_t numberOfBuffers = 4;
    AsyncBufferView  buffers[numberOfBuffers];
    Buffer           buffer;
    SC_TEST_EXPECT(buffer.resizeWithoutInitializing(100));
    // Create parent buffer
    buffers[0] = Span<char>(buffer.toSpan().data(), 100);
    buffers[0].setReusable(true);
    AsyncBuffersPool pool;
    pool.setBuffers(buffers);

    // Get a buffer and fill it with data
    AsyncBufferView::ID parentID;
    Span<char>          parentData;
    SC_TEST_EXPECT(pool.requestNewBuffer(100, parentID, parentData));
    const char* testData = "Hello World! This is a test buffer for child views.";
    memcpy(parentData.data(), testData, strlen(testData));

    // Create child view
    AsyncBufferView::ID childID;
    SC_TEST_EXPECT(pool.createChildView(parentID, 6, 11, childID)); // "World"

    // Check child data
    Span<const char> childData;
    SC_TEST_EXPECT(pool.getReadableData(childID, childData));
    SC_TEST_EXPECT(childData.sizeInBytes() == 11);
    SC_TEST_EXPECT(memcmp(childData.data(), "World! This ", 11) == 0);

    // Verify writable data on child (since parent is writable)
    Span<char> childWritableData;
    SC_TEST_EXPECT(pool.getWritableData(childID, childWritableData));
    SC_TEST_EXPECT(childWritableData.sizeInBytes() == 11);
    childWritableData[0] = 'W'; // "World"

    // Create grandchild view (child of child)
    AsyncBufferView::ID grandchildID;
    SC_TEST_EXPECT(
        pool.createChildView(childID, 7, 4, grandchildID)); // "This" (relative to child: 7+6=13 relative to parent)

    Span<const char> grandchildData;
    SC_TEST_EXPECT(pool.getReadableData(grandchildID, grandchildData));
    SC_TEST_EXPECT(grandchildData.sizeInBytes() == 4);
    SC_TEST_EXPECT(memcmp(grandchildData.data(), "This", 4) == 0);

    // Test error cases
    AsyncBufferView::ID invalidID;
    SC_TEST_EXPECT(not pool.createChildView(AsyncBufferView::ID(999), 0, 10, invalidID)); // Invalid parent
    SC_TEST_EXPECT(not pool.createChildView(parentID, 90, 20, invalidID));                // Out of bounds

    // Verify resizing child view
    pool.setNewBufferSize(childID, 5); // Resize to 5 ("World")
    SC_TEST_EXPECT(pool.getReadableData(childID, childData));
    SC_TEST_EXPECT(childData.sizeInBytes() == 5);
    SC_TEST_EXPECT(memcmp(childData.data(), "World", 5) == 0);

    pool.setNewBufferSize(childID, 10); // Try to expand back (should be ignored)
    SC_TEST_EXPECT(pool.getReadableData(childID, childData));
    SC_TEST_EXPECT(childData.sizeInBytes() == 5); // Still 5

    // Test refcount: when we unref child, parent should still be ref'd
    // Initially parent has 3 refs (1 from request + 1 from child + 1 from grandchild)
    pool.unrefBuffer(childID); // Child deleted, parent refs = 2
    SC_TEST_EXPECT(pool.getBuffer(childID) == nullptr);

    Span<const char> stillValid;
    SC_TEST_EXPECT(pool.getReadableData(parentID, stillValid)); // Parent still accessible

    pool.unrefBuffer(grandchildID); // Grandchild deleted, parent refs = 1
    SC_TEST_EXPECT(pool.getBuffer(grandchildID) == nullptr);

    pool.unrefBuffer(parentID); // Now unref parent, parent refs = 0
    // parentID is NOT nullptr because it was marked as reusable!
    SC_TEST_EXPECT(pool.getBuffer(parentID) != nullptr);
}

void SC::AsyncStreamsTest::bufferPoolErrors()
{
    char            bytes[8] = {};
    AsyncBufferView storage[3];
    storage[0] = Span<char>(bytes);
    storage[0].setReusable(true);
    storage[1] = Span<const char>(bytes);

    AsyncBuffersPool pool;
    pool.setBuffers(storage);

    Span<const char> readable;
    Span<char>       writable;
    Result           invalid = pool.getReadableData(AsyncBufferView::ID(99), readable);
    SC_TEST_EXPECT(not invalid);
    SC_TEST_EXPECT(invalid.category() == AsyncStreamsResultCategory);
    SC_TEST_EXPECT(invalid.errorValue() == static_cast<uint32_t>(AsyncStreamsError::InvalidBufferID));

    Result readonly = pool.getWritableData(AsyncBufferView::ID(1), writable);
    SC_TEST_EXPECT(not readonly);
    SC_TEST_EXPECT(readonly.category() == AsyncStreamsResultCategory);
    SC_TEST_EXPECT(readonly.errorValue() == static_cast<uint32_t>(AsyncStreamsError::BufferNotWritable));

    AsyncBufferView::ID bufferID;
    Result              noBuffer = pool.requestNewBuffer(9, bufferID, writable);
    SC_TEST_EXPECT(not noBuffer);
    SC_TEST_EXPECT(noBuffer.category() == AsyncStreamsResultCategory);
    SC_TEST_EXPECT(noBuffer.errorValue() == static_cast<uint32_t>(AsyncStreamsError::NoReusableBuffer));

    AsyncBufferView fullStorage[1];
    fullStorage[0] = Span<char>(bytes);
    AsyncBuffersPool fullPool;
    fullPool.setBuffers(fullStorage);
    AsyncBufferView extra{Span<char>(bytes)};
    Result          full = fullPool.pushBuffer(move(extra), bufferID);
    SC_TEST_EXPECT(not full);
    SC_TEST_EXPECT(full.errorValue() == static_cast<uint32_t>(AsyncStreamsError::BufferPoolFull));

    AsyncBufferView slices[1];
    Result          zeroSlices = AsyncBuffersPool::sliceInEqualParts(slices, Span<char>(bytes), 0);
    SC_TEST_EXPECT(not zeroSlices);
    SC_TEST_EXPECT(zeroSlices.errorValue() == static_cast<uint32_t>(AsyncStreamsError::InvalidSliceCount));
    Result insufficientSlices = AsyncBuffersPool::sliceInEqualParts(slices, Span<char>(bytes), 2);
    SC_TEST_EXPECT(not insufficientSlices);
    SC_TEST_EXPECT(insufficientSlices.errorValue() ==
                   static_cast<uint32_t>(AsyncStreamsError::InsufficientSliceStorage));

    Result invalidParent = pool.createChildView(AsyncBufferView::ID(99), 0, 1, bufferID);
    SC_TEST_EXPECT(not invalidParent);
    SC_TEST_EXPECT(invalidParent.errorValue() == static_cast<uint32_t>(AsyncStreamsError::InvalidParentBufferID));
    Result outOfBounds = pool.createChildView(AsyncBufferView::ID(0), 7, 2, bufferID);
    SC_TEST_EXPECT(not outOfBounds);
    SC_TEST_EXPECT(outOfBounds.errorValue() == static_cast<uint32_t>(AsyncStreamsError::ChildViewOutOfBounds));
    Result overflow = pool.createChildView(AsyncBufferView::ID(0), static_cast<size_t>(-1), 2, bufferID);
    SC_TEST_EXPECT(not overflow);
    SC_TEST_EXPECT(overflow.errorValue() == static_cast<uint32_t>(AsyncStreamsError::ChildViewOutOfBounds));

    char message[80];
    SC_TEST_EXPECT(formatAsyncStreamsError(outOfBounds, message).status == ResultErrorFormatStatus::Success);
    SC_TEST_EXPECT(formatAsyncStreamsError(Result::Error(ResultCategory(0x7ffffffdu), 17), message).status ==
                   ResultErrorFormatStatus::ForeignCategory);
}

void SC::AsyncStreamsTest::readableErrors()
{
    struct IdleReadable : AsyncReadableStream
    {
        Result asyncRead() override { return Result(true); }
    };

    char            bytes[8] = {};
    AsyncBufferView storage[1];
    storage[0] = Span<char>(bytes);
    storage[0].setReusable(true);
    AsyncBuffersPool pool;
    pool.setBuffers(storage);

    IdleReadable readable;
    Result       beforeInit = readable.start();
    SC_TEST_EXPECT(not beforeInit);
    SC_TEST_EXPECT(beforeInit.category() == AsyncStreamsResultCategory);
    SC_TEST_EXPECT(beforeInit.errorValue() == static_cast<uint32_t>(AsyncStreamsError::ReadableNotReady));

    Result missingQueue = readable.init(pool);
    SC_TEST_EXPECT(not missingQueue);
    SC_TEST_EXPECT(missingQueue.errorValue() == static_cast<uint32_t>(AsyncStreamsError::ReadQueueMissing));

    AsyncReadableStream::Request requests[2];
    readable.setReadQueue(requests);
    SC_TEST_EXPECT(readable.init(pool));
    Result repeatedInit = readable.init(pool);
    SC_TEST_EXPECT(not repeatedInit);
    SC_TEST_EXPECT(repeatedInit.errorValue() == static_cast<uint32_t>(AsyncStreamsError::InvalidReadableState));

    Result observed(true);
    SC_TEST_EXPECT(readable.eventError.addListener([&observed](Result error) { observed = error; }));
    SC_TEST_EXPECT(not readable.push(AsyncBufferView::ID(0), 0));
    SC_TEST_EXPECT(observed.category() == AsyncStreamsResultCategory);
    SC_TEST_EXPECT(observed.errorValue() == static_cast<uint32_t>(AsyncStreamsError::EmptyReadBuffer));

    readable.pushEnd();
    readable.pushEnd();
    SC_TEST_EXPECT(observed.errorValue() == static_cast<uint32_t>(AsyncStreamsError::ReadableEnded));

    IdleReadable uninitialized;
    Result       uninitializedSignal(true);
    SC_TEST_EXPECT(
        uninitialized.eventError.addListener([&uninitializedSignal](Result error) { uninitializedSignal = error; }));
    uninitialized.pushEnd();
    SC_TEST_EXPECT(uninitializedSignal.errorValue() ==
                   static_cast<uint32_t>(AsyncStreamsError::ReadableNotInitialized));

    IdleReadable                 fullQueue;
    AsyncReadableStream::Request fullRequests[2];
    fullQueue.setReadQueue(fullRequests);
    SC_TEST_EXPECT(fullQueue.init(pool));
    AsyncBufferView::ID queueBufferID;
    Span<char>          queueData;
    SC_TEST_EXPECT(pool.requestNewBuffer(1, queueBufferID, queueData));
    SC_TEST_EXPECT(fullQueue.unshift(queueBufferID));
    Result queueFull = fullQueue.unshift(queueBufferID);
    SC_TEST_EXPECT(not queueFull);
    SC_TEST_EXPECT(queueFull.errorValue() == static_cast<uint32_t>(AsyncStreamsError::ReadQueueFull));
    fullQueue.destroy();
    pool.unrefBuffer(queueBufferID);

    struct MissingReactivationReadable : AsyncReadableStream
    {
        Result asyncRead() override
        {
            AsyncBufferView::ID bufferID;
            Span<char>          data;
            SC_TRY(getBuffersPool().requestNewBuffer(1, bufferID, data));
            (void)push(bufferID, 1);
            getBuffersPool().unrefBuffer(bufferID);
            return Result(true);
        }
    } missingReactivation;

    AsyncReadableStream::Request otherRequests[2];
    missingReactivation.setReadQueue(otherRequests);
    SC_TEST_EXPECT(missingReactivation.init(pool));
    Result missingSignal(true);
    SC_TEST_EXPECT(
        missingReactivation.eventError.addListener([&missingSignal](Result error) { missingSignal = error; }));
    SC_TEST_EXPECT(missingReactivation.start());
    SC_TEST_EXPECT(missingSignal.category() == AsyncStreamsResultCategory);
    SC_TEST_EXPECT(missingSignal.errorValue() == static_cast<uint32_t>(AsyncStreamsError::ReadReactivationMissing));
}

void SC::AsyncStreamsTest::writableErrors()
{
    struct PendingWritable : AsyncWritableStream
    {
        Result asyncWrite(AsyncBufferView::ID, Function<void(AsyncBufferView::ID)>) override { return Result(true); }
    };

    char            bytes[8] = {};
    AsyncBufferView storage[1];
    storage[0] = Span<char>(bytes);
    storage[0].setReusable(true);
    AsyncBuffersPool pool;
    pool.setBuffers(storage);

    PendingWritable writable;
    Result          missingQueue = writable.init(pool);
    SC_TEST_EXPECT(not missingQueue);
    SC_TEST_EXPECT(missingQueue.category() == AsyncStreamsResultCategory);
    SC_TEST_EXPECT(missingQueue.errorValue() == static_cast<uint32_t>(AsyncStreamsError::WriteQueueMissing));

    AsyncWritableStream::Request requests[2];
    writable.setWriteQueue(requests);
    writable.setAutoDestroy(false);
    SC_TEST_EXPECT(writable.init(pool));

    AsyncBufferView::ID bufferID;
    Span<char>          data;
    SC_TEST_EXPECT(pool.requestNewBuffer(1, bufferID, data));
    SC_TEST_EXPECT(writable.write(bufferID));
    SC_TEST_EXPECT(writable.write(bufferID));
    Result full = writable.write(bufferID);
    SC_TEST_EXPECT(not full);
    SC_TEST_EXPECT(full.category() == AsyncStreamsResultCategory);
    SC_TEST_EXPECT(full.errorValue() == static_cast<uint32_t>(AsyncStreamsError::WriteQueueFull));

    writable.end();
    Result afterEnd = writable.write(bufferID);
    SC_TEST_EXPECT(not afterEnd);
    SC_TEST_EXPECT(afterEnd.errorValue() == static_cast<uint32_t>(AsyncStreamsError::WriteAfterEnd));

    Result observed(true);
    SC_TEST_EXPECT(writable.eventError.addListener([&observed](Result error) { observed = error; }));
    writable.end();
    SC_TEST_EXPECT(observed.errorValue() == static_cast<uint32_t>(AsyncStreamsError::WritableEndAlreadyCalled));

    writable.destroy();
    pool.unrefBuffer(bufferID);
    char message[80];
    SC_TEST_EXPECT(formatAsyncStreamsError(afterEnd, message).status == ResultErrorFormatStatus::Success);
}

void SC::AsyncStreamsTest::pipelineErrors()
{
    struct IdleReadable : AsyncReadableStream
    {
        Result asyncRead() override { return Result(true); }
    } source;
    struct IdleWritable : AsyncWritableStream
    {
        Result asyncWrite(AsyncBufferView::ID, Function<void(AsyncBufferView::ID)>) override { return Result(true); }
    } sink;
    struct IdleDuplex : AsyncDuplexStream
    {
        Result asyncWrite(AsyncBufferView::ID, Function<void(AsyncBufferView::ID)>) override { return Result(true); }
    } transform;

    AsyncPipeline empty;
    Result        noSource = empty.pipe();
    SC_TEST_EXPECT(not noSource);
    SC_TEST_EXPECT(noSource.category() == AsyncStreamsResultCategory);
    SC_TEST_EXPECT(noSource.errorValue() == static_cast<uint32_t>(AsyncStreamsError::PipelineSourceMissing));

    char            firstBytes[8] = {};
    char            otherBytes[8] = {};
    AsyncBufferView firstStorage[1];
    AsyncBufferView otherStorage[1];
    firstStorage[0] = Span<char>(firstBytes);
    otherStorage[0] = Span<char>(otherBytes);
    AsyncBuffersPool firstPool;
    AsyncBuffersPool otherPool;
    firstPool.setBuffers(firstStorage);
    otherPool.setBuffers(otherStorage);

    AsyncReadableStream::Request sourceRequests[2];
    AsyncWritableStream::Request sinkRequests[2];
    AsyncReadableStream::Request transformReadRequests[2];
    AsyncWritableStream::Request transformWriteRequests[2];
    source.setReadQueue(sourceRequests);
    sink.setWriteQueue(sinkRequests);
    transform.setReadQueue(transformReadRequests);
    transform.setWriteQueue(transformWriteRequests);
    SC_TEST_EXPECT(source.init(firstPool));
    SC_TEST_EXPECT(sink.init(otherPool));
    SC_TEST_EXPECT(transform.AsyncReadableStream::init(firstPool));
    SC_TEST_EXPECT(transform.AsyncWritableStream::init(otherPool));

    AsyncPipeline noSink;
    noSink.source      = &source;
    Result missingSink = noSink.pipe();
    SC_TEST_EXPECT(not missingSink);
    SC_TEST_EXPECT(missingSink.errorValue() == static_cast<uint32_t>(AsyncStreamsError::PipelineSinkMissing));
    noSink.source = nullptr;

    AsyncPipeline mismatchedSink;
    mismatchedSink.source   = &source;
    mismatchedSink.sinks[0] = &sink;
    Result sinkMismatch     = mismatchedSink.pipe();
    SC_TEST_EXPECT(not sinkMismatch);
    SC_TEST_EXPECT(sinkMismatch.errorValue() == static_cast<uint32_t>(AsyncStreamsError::PipelineBufferPoolMismatch));
    mismatchedSink.source   = nullptr;
    mismatchedSink.sinks[0] = nullptr;

    AsyncWritableStream::Request compatibleSinkRequests[2];
    IdleWritable                 compatibleSink;
    compatibleSink.setWriteQueue(compatibleSinkRequests);
    SC_TEST_EXPECT(compatibleSink.init(firstPool));

    AsyncPipeline mismatchedTransform;
    mismatchedTransform.source        = &source;
    mismatchedTransform.transforms[0] = &transform;
    mismatchedTransform.sinks[0]      = &compatibleSink;
    Result transformMismatch          = mismatchedTransform.pipe();
    SC_TEST_EXPECT(not transformMismatch);
    SC_TEST_EXPECT(transformMismatch.errorValue() ==
                   static_cast<uint32_t>(AsyncStreamsError::PipelineBufferPoolMismatch));
    mismatchedTransform.source        = nullptr;
    mismatchedTransform.transforms[0] = nullptr;
    mismatchedTransform.sinks[0]      = nullptr;
}

void SC::AsyncStreamsTest::transformFinalizeError()
{
    static constexpr ResultCategory ForeignCategory = ResultCategory(0x7ffffffdu);
    struct FailingTransform : AsyncTransformStream
    {
        Result onProcess(Span<const char>, Span<char>) override { return Result(true); }
        Result onFinalize(Span<char>) override { return Result::Error(ForeignCategory, 44); }
    } transform;

    char            bytes[16] = {};
    AsyncBufferView storage[1];
    storage[0] = Span<char>(bytes);
    storage[0].setReusable(true);
    AsyncBuffersPool pool;
    pool.setBuffers(storage);

    AsyncReadableStream::Request readableRequests[2];
    AsyncWritableStream::Request writableRequests[2];
    SC_TEST_EXPECT(transform.init(pool, readableRequests, writableRequests));
    transform.AsyncWritableStream::setAutoDestroy(false);

    Result observed(true);
    SC_TEST_EXPECT(
        transform.AsyncWritableStream::eventError.addListener([&observed](Result error) { observed = error; }));
    transform.AsyncWritableStream::end();
    SC_TEST_EXPECT(not observed);
    SC_TEST_EXPECT(observed.category() == ForeignCategory);
    SC_TEST_EXPECT(observed.errorValue() == 44);
    AsyncBufferView::ID recoveredID;
    Span<char>          recoveredData;
    SC_TEST_EXPECT(pool.requestNewBuffer(1, recoveredID, recoveredData));
    pool.unrefBuffer(recoveredID);
}

void SC::AsyncStreamsTest::unshift()
{
    AsyncBufferView::ID bufferID;
    Span<char>          data;
    AsyncBufferView     buffers[1];
    Buffer              buffer;
    SC_TEST_EXPECT(buffer.resizeWithoutInitializing(123));
    buffers[0] = buffer.toSpan();
    buffers[0].setReusable(true);

    AsyncBuffersPool pool;
    pool.setBuffers(buffers);

    struct TestReadableStream : public AsyncReadableStream
    {
        int  step    = 0;
        bool success = true;

        virtual Result asyncRead() override
        {
            step++;
            // We do nothing here, just waiting for push
            return Result(true);
        }
    };
    TestReadableStream           readable;
    AsyncReadableStream::Request requests[3];
    readable.setReadQueue(requests); // Capacity 2
    SC_TEST_EXPECT(readable.init(pool));

    SC_TEST_EXPECT(readable.getBuffersPool().requestNewBuffer(123, bufferID, data));

    // 1. Manually unshift a buffer
    char content[] = "123";
    memcpy(data.data(), content, 3);
    readable.getBuffersPool().setNewBufferSize(bufferID, 3);
    SC_TRUST_RESULT(readable.unshift(bufferID));
    // Release our reference so that the stream is the only owner and can recycle it after emission
    pool.unrefBuffer(bufferID);

    // 2. Start reading, it should immediately receive the unshifted buffer
    SC_TEST_EXPECT(readable.eventData.addListener(
        [&readable](AsyncBufferView::ID id)
        {
            Span<const char> readData;
            SC_TRUST_RESULT(readable.getBuffersPool().getReadableData(id, readData));
            StringView str = StringView(readData, false, StringEncoding::Ascii);
            if (str != "123")
                readable.success = false;
            // Should be received before asyncRead is even called or right at start
            if (readable.step != 0)
                readable.success = false;
        }));

    SC_TRUST_RESULT(readable.start());
    SC_TEST_EXPECT(readable.success);

    // Cleanup to allow re-use of buffer for next check
    // In this test we only have 1 buffer so we rely on unref happening in emitOnData (which calls unrefBuffer)
    // But readableStream.emitOnData calls `buffers->unrefBuffer(request.bufferID)`

    // We need to check if we can push again.
    // Since we consumed the buffer in the listener (implied by just receiving it, we don't unref it ourselves if we
    // don't hold it, but wait, readable stream unrefs it when emitting). So the buffer should indeed be free now if
    // refs went to 0.

    AsyncBufferView::ID bufferID2;
    Span<char>          data2;
    // Verify we can still push normally after unshift
    SC_TRUST_RESULT(readable.getBuffersPool().requestNewBuffer(123, bufferID2, data2));
    SC_TEST_EXPECT(readable.push(bufferID2, 10));
}

void SC::AsyncStreamsTest::pipelineBackpressureSyncSource()
{
    static constexpr char payload[] = "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";

    constexpr size_t numberOfBuffers = 4;
    AsyncBufferView  buffers[numberOfBuffers];
    Buffer           buffer;
    SC_TEST_EXPECT(buffer.resizeWithoutInitializing(numberOfBuffers));
    for (size_t idx = 0; idx < numberOfBuffers; ++idx)
    {
        Span<char> writableData;
        SC_TEST_EXPECT(buffer.toSpan().sliceStartLength(idx, 1, writableData));
        buffers[idx] = writableData;
        buffers[idx].setReusable(true);
    }
    AsyncBuffersPool pool;
    pool.setBuffers(buffers);

    struct ManualWritableStream : public AsyncWritableStream
    {
        Function<void(AsyncBufferView::ID)> callback;
        AsyncBufferView::ID                 bufferID;
        String                              concatenated = StringEncoding::Ascii;

        virtual Result asyncWrite(AsyncBufferView::ID incomingBufferID, Function<void(AsyncBufferView::ID)> cb) override
        {
            Span<const char> data;
            SC_TRY(getBuffersPool().getReadableData(incomingBufferID, data));
            bufferID = incomingBufferID;
            callback = move(cb);
            SC_TRY(StringBuilder::createForAppendingTo(concatenated)
                       .append(StringView(StringSpan(data, false, StringEncoding::Ascii))));
            return Result(true);
        }

        void finishOneWrite()
        {
            auto savedCallback = move(callback);
            callback           = {};
            finishedWriting(bufferID, move(savedCallback), Result(true));
        }
    };

    struct SyncReadableStream : public AsyncReadableStream
    {
        Span<const char> payload;
        size_t           index = 0;

        virtual Result asyncRead() override
        {
            if (index < payload.sizeInBytes())
            {
                AsyncBufferView::ID bufferID;
                Span<char>          writableData;
                if (getBufferOrPause(1, bufferID, writableData))
                {
                    writableData[0]           = payload[index];
                    const bool shouldContinue = push(bufferID, 1);
                    getBuffersPool().unrefBuffer(bufferID);
                    index += 1;
                    if (shouldContinue)
                    {
                        reactivate(true);
                    }
                }
            }
            else
            {
                pushEnd();
            }
            return Result(true);
        }
    };

    SyncReadableStream           readable;
    AsyncReadableStream::Request readRequests[3];
    readable.setReadQueue(readRequests);
    readable.payload = {payload, sizeof(payload) - 1};
    SC_TEST_EXPECT(readable.init(pool));

    ManualWritableStream         writable;
    AsyncWritableStream::Request writeRequests[2]; // N-1 usable slots => 1
    writable.setWriteQueue(writeRequests);
    SC_TEST_EXPECT(writable.init(pool));

    AsyncPipeline pipeline;
    pipeline.source   = &readable;
    pipeline.sinks[0] = &writable;
    (void)readable.eventError.addListener([this](Result res) { SC_TEST_EXPECT(res); });
    (void)writable.eventError.addListener([this](Result res) { SC_TEST_EXPECT(res); });
    (void)pipeline.eventError.addListener([this](Result res) { SC_TEST_EXPECT(res); });

    SC_TEST_EXPECT(pipeline.pipe());
    SC_TEST_EXPECT(pipeline.start());

    size_t maxIterations = 1024;
    while (writable.callback.isValid() and maxIterations > 0)
    {
        writable.finishOneWrite();
        maxIterations -= 1;
    }

    SC_TEST_EXPECT(maxIterations > 0);
    SC_TEST_EXPECT(readable.isEnded());
    SC_TEST_EXPECT(not writable.callback.isValid());
    SC_TEST_EXPECT(writable.concatenated == payload);
}

void SC::AsyncStreamsTest::pipelineBackpressureAsyncSource()
{
    static constexpr char payload[] = "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";

    AsyncEventLoop loop;
    SC_TEST_EXPECT(loop.create());

    constexpr size_t numberOfBuffers = 4;
    AsyncBufferView  buffers[numberOfBuffers];
    Buffer           buffer;
    SC_TEST_EXPECT(buffer.resizeWithoutInitializing(numberOfBuffers));
    for (size_t idx = 0; idx < numberOfBuffers; ++idx)
    {
        Span<char> writableData;
        SC_TEST_EXPECT(buffer.toSpan().sliceStartLength(idx, 1, writableData));
        buffers[idx] = writableData;
        buffers[idx].setReusable(true);
    }
    AsyncBuffersPool pool;
    pool.setBuffers(buffers);

    struct DelayedWritableStream : public AsyncWritableStream
    {
        AsyncEventLoop*                     eventLoop = nullptr;
        AsyncLoopTimeout                    timeout;
        Function<void(AsyncBufferView::ID)> callback;
        AsyncBufferView::ID                 bufferID;
        String                              concatenated = StringEncoding::Ascii;

        virtual Result asyncWrite(AsyncBufferView::ID incomingBufferID, Function<void(AsyncBufferView::ID)> cb) override
        {
            Span<const char> data;
            SC_TRY(getBuffersPool().getReadableData(incomingBufferID, data));
            bufferID = incomingBufferID;
            callback = move(cb);
            SC_TRY(StringBuilder::createForAppendingTo(concatenated)
                       .append(StringView(StringSpan(data, false, StringEncoding::Ascii))));
            timeout.callback = [this](AsyncLoopTimeout::Result&)
            {
                auto savedCallback = move(callback);
                callback           = {};
                finishedWriting(bufferID, move(savedCallback), Result(true));
            };
            return timeout.start(*eventLoop, TimeMs{1});
        }
    };

    struct AsyncReadableStreamWithTimeout : public AsyncReadableStream
    {
        AsyncEventLoop*  eventLoop = nullptr;
        AsyncLoopTimeout timeout;
        Span<const char> payload;
        size_t           index = 0;

        virtual Result asyncRead() override
        {
            if (index >= payload.sizeInBytes())
            {
                pushEnd();
                return Result(true);
            }

            timeout.callback = [this](AsyncLoopTimeout::Result&)
            {
                AsyncBufferView::ID bufferID;
                Span<char>          writableData;
                if (getBufferOrPause(1, bufferID, writableData))
                {
                    writableData[0]           = payload[index];
                    const bool shouldContinue = push(bufferID, 1);
                    getBuffersPool().unrefBuffer(bufferID);
                    index += 1;
                    if (shouldContinue)
                    {
                        reactivate(true);
                    }
                }
            };
            return timeout.start(*eventLoop, TimeMs{1});
        }
    };

    AsyncReadableStreamWithTimeout readable;
    AsyncReadableStream::Request   readRequests[3];
    readable.setReadQueue(readRequests);
    readable.eventLoop = &loop;
    readable.payload   = {payload, sizeof(payload) - 1};
    SC_TEST_EXPECT(readable.init(pool));

    DelayedWritableStream        writable;
    AsyncWritableStream::Request writeRequests[2]; // N-1 usable slots => 1
    writable.setWriteQueue(writeRequests);
    writable.eventLoop = &loop;
    SC_TEST_EXPECT(writable.init(pool));

    AsyncPipeline pipeline;
    pipeline.source   = &readable;
    pipeline.sinks[0] = &writable;
    (void)readable.eventError.addListener([this](Result res) { SC_TEST_EXPECT(res); });
    (void)writable.eventError.addListener([this](Result res) { SC_TEST_EXPECT(res); });
    (void)pipeline.eventError.addListener([this](Result res) { SC_TEST_EXPECT(res); });

#if SC_PLATFORM_WINDOWS
    static constexpr int64_t watchdogTimeoutMs = 10000;
#else
    static constexpr int64_t watchdogTimeoutMs = 2000;
#endif

    AsyncLoopTimeout timeout;
    timeout.callback = [this](AsyncLoopTimeout::Result&)
    { SC_TEST_EXPECT("Test never finished. Event Loop is stuck. Timeout expired." && false); };
    SC_TEST_EXPECT(timeout.start(loop, TimeMs{watchdogTimeoutMs}));
    loop.excludeFromActiveCount(timeout);

    SC_TEST_EXPECT(pipeline.pipe());
    SC_TEST_EXPECT(pipeline.start());
    SC_TEST_EXPECT(loop.run());
    SC_TEST_EXPECT(writable.concatenated == payload);
}

namespace SC
{
void runAsyncStreamTest(SC::TestReport& report) { AsyncStreamsTest test(report); }
} // namespace SC

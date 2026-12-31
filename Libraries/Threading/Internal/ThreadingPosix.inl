// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#include "../Threading.h"

#include <errno.h> // errno
#include <pthread.h>
#if SC_PLATFORM_OPENBSD
#include <pthread_np.h>
#endif
#include <string.h> // memcpy
#include <unistd.h> // usleep
SC::Mutex::Mutex() { pthread_mutex_init(&mutex.reinterpret_as<pthread_mutex_t>(), 0); }
SC::Mutex::~Mutex() { pthread_mutex_destroy(&mutex.reinterpret_as<pthread_mutex_t>()); }
void SC::Mutex::lock() { pthread_mutex_lock(&mutex.reinterpret_as<pthread_mutex_t>()); }
void SC::Mutex::unlock() { pthread_mutex_unlock(&mutex.reinterpret_as<pthread_mutex_t>()); }

SC::ConditionVariable::ConditionVariable() { pthread_cond_init(&condition.reinterpret_as<pthread_cond_t>(), 0); }
SC::ConditionVariable::~ConditionVariable() { pthread_cond_destroy(&condition.reinterpret_as<pthread_cond_t>()); }
void SC::ConditionVariable::wait(Mutex& mutex)
{
    pthread_cond_wait(&condition.reinterpret_as<pthread_cond_t>(), &mutex.mutex.reinterpret_as<pthread_mutex_t>());
}
void SC::ConditionVariable::signal() { pthread_cond_signal(&condition.reinterpret_as<pthread_cond_t>()); }
void SC::ConditionVariable::broadcast() { pthread_cond_broadcast(&condition.reinterpret_as<pthread_cond_t>()); }

struct SC::Thread::Internal
{
    using NativeHandle       = pthread_t;
    using CallbackReturnType = void*;

    static CallbackReturnType threadFunc(void* argument)
    {
        Thread& self = *static_cast<Thread*>(argument);
        self.userFunction(self);
        return 0;
    }

    [[nodiscard]] static ResultThreading createThread(Thread& self, OpaqueThread& opaqueThread,
                                                      void* (*threadFunc)(void* argument))
    {
        const int res = pthread_create(&opaqueThread.reinterpret_as<pthread_t>(), 0, threadFunc, &self);
        if (res != 0)
        {
            return ResultThreading(ThreadingError::ThreadCreationFailed, ThreadingErrorDetail::PosixPthreadCreate,
                                   static_cast<uint32_t>(res));
        }
        return ResultThreading(true);
    }

    static void setThreadName(const char* nameNullTerminated)
    {
#if SC_PLATFORM_APPLE
        pthread_setname_np(nameNullTerminated);
#elif SC_PLATFORM_LINUX || SC_PLATFORM_FREEBSD
        pthread_setname_np(pthread_self(), nameNullTerminated);
#elif SC_PLATFORM_OPENBSD
        pthread_set_name_np(pthread_self(), nameNullTerminated);
#elif SC_PLATFORM_NETBSD
        pthread_setname_np(pthread_self(), "%s", const_cast<char*>(nameNullTerminated));
#endif
    }

    [[nodiscard]] static ResultThreading joinThread(OpaqueThread& threadNative)
    {
        int res = pthread_join(threadNative.reinterpret_as<pthread_t>(), 0);
        if (res != 0)
        {
            return ResultThreading(ThreadingError::ThreadJoinFailed, ThreadingErrorDetail::PosixPthreadJoin,
                                   static_cast<uint32_t>(res));
        }
        return ResultThreading(true);
    }

    [[nodiscard]] static ResultThreading detachThread(OpaqueThread& threadNative)
    {
        int res = pthread_detach(threadNative.reinterpret_as<pthread_t>());
        if (res != 0)
        {
            return ResultThreading(ThreadingError::ThreadDetachFailed, ThreadingErrorDetail::PosixPthreadDetach,
                                   static_cast<uint32_t>(res));
        }
        return ResultThreading(true);
    }
};

#if !SC_PLATFORM_APPLE && !SC_PLATFORM_EMSCRIPTEN
static SC::uint64_t scThreadIDValueFromNative(pthread_t thread)
{
    SC::uint64_t value = 0;
    static_assert(sizeof(pthread_t) <= sizeof(value), "pthread_t does not fit in uint64_t");
    memcpy(&value, &thread, sizeof(thread));
    return value;
}
#endif

void SC::Thread::Sleep(uint32_t milliseconds)
{
    int rc;
    do
    {
        rc = ::usleep(milliseconds * 1000);
    } while (rc == -1 && errno == EINTR);
}

SC::uint64_t SC::Thread::CurrentThreadID()
{
#if SC_PLATFORM_EMSCRIPTEN
    return 0;
#elif SC_PLATFORM_APPLE
    uint64_t tid;
    pthread_threadid_np(NULL, &tid);
    return tid;
#else
    // Some libcs declare pthread_self as const. A fiber may resume on another thread,
    // so even an inlined caller must perform a fresh lookup after a context switch.
    auto volatile currentThread = &pthread_self;
    return scThreadIDValueFromNative(currentThread());
#endif
}

SC::uint64_t SC::Thread::threadID()
{
#if SC_PLATFORM_EMSCRIPTEN
    return 0;
#else
    OpaqueThread* threadNative = nullptr;
    if (thread.get(threadNative))
    {
#if SC_PLATFORM_APPLE
        uint64_t tid;
        pthread_threadid_np(threadNative->reinterpret_as<pthread_t>(), &tid);
        return tid;
#else
        return scThreadIDValueFromNative(threadNative->reinterpret_as<pthread_t>());
#endif
    }
    return 0;
#endif
}

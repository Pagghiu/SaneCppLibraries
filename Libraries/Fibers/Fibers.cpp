// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#if defined(__APPLE__) && !defined(_XOPEN_SOURCE)
#define _XOPEN_SOURCE 700
#define _DARWIN_C_SOURCE
#elif defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif

#include "Fibers.h"

#define SC_ASSERT_PROVIDER FibersAssert
#include "../Common/Assert.inl"

#include "Internal/FiberContext.h"
#include <stdlib.h>
#include <string.h>

#if SC_PLATFORM_WINDOWS
#include <windows.h>
#if SC_COMPILER_MSVC || SC_COMPILER_CLANG_CL
extern "C"
{
    char __stdcall _InterlockedCompareExchange8(char volatile* destination, char exchange, char comparand);
    char __stdcall _InterlockedExchange8(char volatile* target, char value);
}
#endif
#else
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#if SC_PLATFORM_LINUX
#include <sched.h>
#elif SC_PLATFORM_APPLE
#include <sys/proc.h>
#include <sys/sysctl.h>
#elif SC_PLATFORM_FREEBSD
#include <sys/proc.h>
#include <sys/sysctl.h>
#include <sys/user.h>
#elif SC_PLATFORM_NETBSD
#include <sys/sysctl.h>
#elif SC_PLATFORM_OPENBSD
#include <sys/proc.h>
#include <sys/sysctl.h>
#endif
#include <sys/mman.h>
#if !SC_PLATFORM_OPENBSD
#include <ucontext.h>
#endif
#include <unistd.h>

namespace SC
{
namespace FiberVirtualReservation
{
#include "../Common/PosixVirtualReservation.inl"
} // namespace FiberVirtualReservation
} // namespace SC
#endif

#if SC_COMPILER_FILC && defined(__GLIBC__)
extern "C"
{
#include <pizlonated_runtime.h>
}
#endif

namespace SC
{
void fiberContextEnter(FiberContextEntry entry, void* userData);
}

// On native POSIX targets the only caller is assembly, invisible to LTO.
#if !SC_PLATFORM_WINDOWS && !SC_COMPILER_FILC
extern "C" __attribute__((used)) void SC_fiberContextEnter(SC::FiberContextEntry entry, void* userData);
#endif
extern "C" void SC_fiberContextEnter(SC::FiberContextEntry entry, void* userData)
{
    SC::fiberContextEnter(entry, userData);
}

namespace SC
{
namespace
{
#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#define SC_FIBERS_HAS_ADDRESS_SANITIZER 1
#endif
#endif

#if defined(__SANITIZE_ADDRESS__)
#define SC_FIBERS_HAS_ADDRESS_SANITIZER 1
#endif

#if !defined(SC_FIBERS_HAS_ADDRESS_SANITIZER)
#define SC_FIBERS_HAS_ADDRESS_SANITIZER 0
#endif

#if SC_FIBERS_HAS_ADDRESS_SANITIZER
extern "C" void __asan_unpoison_memory_region(void const volatile* address, size_t size);

static void fiberSanitizerUnpoisonMemory(void* memory, size_t size) { __asan_unpoison_memory_region(memory, size); }
#else
static void fiberSanitizerUnpoisonMemory(void*, size_t) {}
#endif

static void* alignDown(void* pointer, size_t alignment)
{
    const size_t address        = reinterpret_cast<size_t>(pointer);
    const size_t alignedAddress = address & ~(alignment - 1);
    return static_cast<char*>(pointer) - (address - alignedAddress);
}

static void* alignPointer(void* pointer, size_t alignment)
{
    const size_t address        = reinterpret_cast<size_t>(pointer);
    const size_t alignedAddress = (address + alignment - 1) & ~(alignment - 1);
    return static_cast<char*>(pointer) + (alignedAddress - address);
}

static size_t alignSize(size_t value, size_t alignment) { return (value + alignment - 1) & ~(alignment - 1); }

static bool isPowerOfTwo(size_t value) { return value != 0 and (value & (value - 1)) == 0; }

static size_t fiberAllocatorPageSize()
{
#if SC_PLATFORM_WINDOWS
    static const size_t pageSize = []()
    {
        SYSTEM_INFO sysInfo;
        GetSystemInfo(&sysInfo);
        return static_cast<size_t>(sysInfo.dwPageSize);
    }();
#else
    static const size_t pageSize = static_cast<size_t>(sysconf(_SC_PAGESIZE));
#endif
    return pageSize;
}

static size_t roundUpToFiberAllocatorPageSize(size_t size)
{
    const size_t pageSize = fiberAllocatorPageSize();
    return (size + pageSize - 1) / pageSize * pageSize;
}

static void* fiberReserveVirtualMemory(size_t size)
{
#if SC_PLATFORM_WINDOWS
    return ::VirtualAlloc(nullptr, size, MEM_RESERVE, PAGE_NOACCESS);
#else
    return FiberVirtualReservation::reserveReadWritePages(size);
#endif
}

} // namespace

struct FiberVirtualMemory
{
    void*  memory         = nullptr;
    size_t reservedBytes  = 0;
    size_t committedBytes = 0;

    ~FiberVirtualMemory() { release(); }

    static size_t getPageSize() { return fiberAllocatorPageSize(); }

    static size_t roundUpToPageSize(size_t size) { return roundUpToFiberAllocatorPageSize(size); }

    bool reserve(size_t maxCapacityInBytes, size_t metadataPrefix = 0)
    {
        if (memory != nullptr)
        {
            return false;
        }
        reservedBytes  = roundUpToPageSize(maxCapacityInBytes);
        committedBytes = 0;
        memory         = fiberReserveVirtualMemory(reservedBytes);
#if SC_PLATFORM_OPENBSD
        if (memory != nullptr)
        {
            void*        stackBegin = static_cast<char*>(memory) + metadataPrefix;
            const size_t stackBytes = reservedBytes - metadataPrefix;
            if (::mmap(stackBegin, stackBytes, PROT_READ | PROT_WRITE,
                       MAP_PRIVATE | MAP_ANONYMOUS | MAP_STACK | MAP_FIXED, -1, 0) == MAP_FAILED or
                ::mprotect(stackBegin, stackBytes, PROT_NONE) != 0)
            {
                release();
            }
        }
#else
        (void)metadataPrefix;
#endif
        return memory != nullptr;
    }

    bool commit(size_t sizeInBytes)
    {
        if (memory == nullptr or sizeInBytes > reservedBytes)
        {
            return false;
        }
        if (sizeInBytes <= committedBytes)
        {
            return true;
        }

        const size_t targetCommittedBytes = roundUpToPageSize(sizeInBytes);
        void*        commitAddress        = static_cast<char*>(memory) + committedBytes;
        const size_t bytesToCommit        = targetCommittedBytes - committedBytes;
#if SC_PLATFORM_WINDOWS
        if (::VirtualAlloc(commitAddress, bytesToCommit, MEM_COMMIT, PAGE_READWRITE) == nullptr)
        {
            return false;
        }
#else
        if (::mprotect(commitAddress, bytesToCommit, PROT_READ | PROT_WRITE) != 0)
        {
            return false;
        }
#endif
        fiberSanitizerUnpoisonMemory(commitAddress, bytesToCommit);
        committedBytes = targetCommittedBytes;
        return true;
    }

    void release()
    {
        if (memory == nullptr)
        {
            return;
        }
#if SC_PLATFORM_WINDOWS
        const bool result = ::VirtualFree(memory, 0, MEM_RELEASE) == TRUE;
#else
        const bool result = ::munmap(memory, reservedBytes) == 0;
#endif
        SC_FIBERS_ASSERT_RELEASE(result);
        memory         = nullptr;
        reservedBytes  = 0;
        committedBytes = 0;
    }

    void* data() const { return memory; }

    size_t capacity() const { return reservedBytes; }
};

namespace
{
struct FiberAllocationHeader
{
    FiberAllocator* allocator          = nullptr;
    void*           rawAllocation      = nullptr;
    void*           blockHeader        = nullptr;
    size_t          requestedBytes     = 0;
    size_t          allocatedBytes     = 0;
    size_t          requestedAlignment = 0;
};

static FiberAllocationHeader& fiberAllocationHeaderFromMemory(void* memory)
{
    return *(reinterpret_cast<FiberAllocationHeader*>(memory) - 1);
}

static constexpr char FiberStackHighWaterMark = static_cast<char>(0xA5);

#if SC_PLATFORM_APPLE
#define SC_FIBER_CONTEXT_ENTER_SYMBOL "_SC_fiberContextEnter"
#else
#define SC_FIBER_CONTEXT_ENTER_SYMBOL "SC_fiberContextEnter"
#endif

// A suspended frame can resume on another thread. Keep TLS lookups in a fresh
// call frame so the optimizer cannot carry the address of a TLS slot across a switch.
#if SC_PLATFORM_WINDOWS
#define SC_FIBERS_NO_INLINE __declspec(noinline)
#else
#define SC_FIBERS_NO_INLINE __attribute__((noinline))
#endif

#if SC_FIBERS_HAS_ADDRESS_SANITIZER
extern "C" void __sanitizer_start_switch_fiber(void** fakeStackSave, const void* bottom, size_t size);
extern "C" void __sanitizer_finish_switch_fiber(void* fakeStackSave, const void** bottomOld, size_t* sizeOld);

static thread_local FiberContext* fiberContextPreviousContext  = nullptr;
static thread_local bool          fiberContextPreviousFinished = false;

static SC_FIBERS_NO_INLINE void fiberContextStartSwitch(FiberContext& from, FiberContext& to, bool finish)
{
    fiberContextPreviousContext  = &from;
    fiberContextPreviousFinished = finish;
    __sanitizer_start_switch_fiber(finish ? nullptr : &from.asanFakeStack, to.stackBottom, to.stackSize);
    if (finish)
    {
        from.asanFakeStack = nullptr;
    }
}

static SC_FIBERS_NO_INLINE void fiberContextFinishSwitch(void* fakeStackSave)
{
    const void* oldStackBottom = nullptr;
    size_t      oldStackSize   = 0;
    __sanitizer_finish_switch_fiber(fakeStackSave, &oldStackBottom, &oldStackSize);
    if (fiberContextPreviousContext != nullptr)
    {
        fiberContextPreviousContext->stackBottom = oldStackBottom;
        fiberContextPreviousContext->stackSize   = oldStackSize;
        if (fiberContextPreviousFinished)
        {
            // The completed fiber never unwinds its entry frames. Return its caller-owned storage without stale poison.
            fiberSanitizerUnpoisonMemory(const_cast<void*>(oldStackBottom), oldStackSize);
        }
        fiberContextPreviousContext  = nullptr;
        fiberContextPreviousFinished = false;
    }
}
#else
static void fiberContextStartSwitch(FiberContext&, FiberContext&, bool) {}
static void fiberContextFinishSwitch(void*) {}
#endif

static void fiberContextReturned()
{
    SC_FIBERS_ASSERT_RELEASE(false);
    Assert::unreachable();
}

static Result fiberProtectNoAccess(void* memory, size_t size)
{
    if (memory == nullptr or size == 0)
    {
        return Result(true);
    }
#if SC_PLATFORM_WINDOWS
    DWORD previousProtection = 0;
    if (::VirtualProtect(memory, size, PAGE_NOACCESS, &previousProtection) == FALSE)
    {
        return Result::Error(FibersResultCategory, FibersError::MemoryProtectionFailed);
    }
#else
    if (::mprotect(memory, size, PROT_NONE) != 0)
    {
        return Result::Error(FibersResultCategory, FibersError::MemoryProtectionFailed);
    }
#endif
    return Result(true);
}

static Result fiberCommitReadWrite(void* memory, size_t size)
{
    if (memory == nullptr or size == 0)
    {
        return Result(true);
    }
#if SC_PLATFORM_WINDOWS
    if (::VirtualAlloc(memory, size, MEM_COMMIT, PAGE_READWRITE) == nullptr)
    {
        return Result::Error(FibersResultCategory, FibersError::MemoryCommitFailed);
    }
#else
    if (::mprotect(memory, size, PROT_READ | PROT_WRITE) != 0)
    {
        return Result::Error(FibersResultCategory, FibersError::MemoryCommitFailed);
    }
#endif
    fiberSanitizerUnpoisonMemory(memory, size);
    return Result(true);
}

static Result fiberDecommitNoAccess(void* memory, size_t size)
{
    if (memory == nullptr or size == 0)
    {
        return Result(true);
    }
#if SC_PLATFORM_WINDOWS
    if (::VirtualFree(memory, size, MEM_DECOMMIT) == FALSE)
    {
        return Result::Error(FibersResultCategory, FibersError::MemoryDecommitFailed);
    }
#else
    if (::mprotect(memory, size, PROT_NONE) != 0)
    {
        return Result::Error(FibersResultCategory, FibersError::MemoryDecommitFailed);
    }
#if SC_PLATFORM_NETBSD || SC_PLATFORM_FREEBSD
    // Released stacks need no retained contents. BSD's MADV_DONTNEED only lowers page priority.
    constexpr int discardAdvice = MADV_FREE;
#else
    constexpr int discardAdvice = MADV_DONTNEED;
#endif
    if (::madvise(memory, size, discardAdvice) != 0)
    {
        return Result::Error(FibersResultCategory, FibersError::MemoryReleaseFailed);
    }
#endif
    return Result(true);
}

} // namespace

struct FiberStackGrowthRuntimeInternal;
struct FiberStackGrowthThreadInternal;

struct FiberStackGrowthActiveStack
{
    char*            stackBegin          = nullptr;
    char*            stackEnd            = nullptr;
    volatile size_t* committedBytes      = nullptr;
    volatile size_t* classCommittedBytes = nullptr;
    volatile size_t* classPeakBytes      = nullptr;
    size_t           metadataBytes       = 0;
    size_t           growthBytes         = 0;
#if SC_PLATFORM_WINDOWS
    void* previousStackBase  = nullptr;
    void* previousStackLimit = nullptr;
#else
    volatile sig_atomic_t handlingFault = 0;
#endif
};

static volatile int32_t                             fiberStackGrowthLifecycleLock = 0;
static FiberStackGrowthRuntimeInternal*             fiberStackGrowthRuntime       = nullptr;
static thread_local FiberStackGrowthThreadInternal* fiberStackGrowthThread        = nullptr;
static thread_local FiberStackGrowthActiveStack     fiberStackGrowthActiveStack;

static FiberStackGrowthRuntimeInternal* fiberStackGrowthRuntimeLoad()
{
#if SC_PLATFORM_WINDOWS
    return fiberStackGrowthRuntime;
#else
    return __atomic_load_n(&fiberStackGrowthRuntime, __ATOMIC_ACQUIRE);
#endif
}

static void fiberStackGrowthRuntimeStore(FiberStackGrowthRuntimeInternal* runtime)
{
#if SC_PLATFORM_WINDOWS
    fiberStackGrowthRuntime = runtime;
#else
    __atomic_store_n(&fiberStackGrowthRuntime, runtime, __ATOMIC_RELEASE);
#endif
}

static void fiberStackGrowthLock()
{
#if SC_PLATFORM_WINDOWS
    while (InterlockedCompareExchange(reinterpret_cast<volatile long*>(&fiberStackGrowthLifecycleLock), 1, 0) != 0) {}
#else
    int32_t expected = 0;
    while (not __atomic_compare_exchange_n(&fiberStackGrowthLifecycleLock, &expected, 1, false, __ATOMIC_ACQUIRE,
                                           __ATOMIC_RELAXED))
    {
        expected = 0;
    }
#endif
}

static void fiberStackGrowthUnlock()
{
#if SC_PLATFORM_WINDOWS
    InterlockedExchange(reinterpret_cast<volatile long*>(&fiberStackGrowthLifecycleLock), 0);
#else
    __atomic_store_n(&fiberStackGrowthLifecycleLock, 0, __ATOMIC_RELEASE);
#endif
}

// Enable incremental stacks on BSD only on architectures with a known interrupted stack pointer.
#if (SC_PLATFORM_NETBSD || SC_PLATFORM_FREEBSD || SC_PLATFORM_OPENBSD) && !SC_PLATFORM_ARM64 && !defined(__x86_64__)
#define SC_FIBERS_HAS_STACK_GROWTH_CONTEXT 0
#else
#define SC_FIBERS_HAS_STACK_GROWTH_CONTEXT 1
#endif

#if !SC_FIBERS_HAS_ADDRESS_SANITIZER && SC_FIBERS_HAS_STACK_GROWTH_CONTEXT
static bool fiberStackGrowthDebuggerAttached()
{
#if SC_PLATFORM_WINDOWS
    return IsDebuggerPresent() != FALSE;
#elif SC_PLATFORM_APPLE
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PID, getpid()};

    struct kinfo_proc processInformation = {};
    size_t            informationSize    = sizeof(processInformation);
    return sysctl(mib, 4, &processInformation, &informationSize, nullptr, 0) == 0 and
           (processInformation.kp_proc.p_flag & P_TRACED) != 0;
#elif SC_PLATFORM_FREEBSD
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PID, getpid()};

    struct kinfo_proc processInformation = {};
    size_t            informationSize    = sizeof(processInformation);
    return sysctl(mib, 4, &processInformation, &informationSize, nullptr, 0) == 0 and
           informationSize == sizeof(processInformation) and (processInformation.ki_flag & P_TRACED) != 0;
#elif SC_PLATFORM_NETBSD
    struct kinfo_proc2 processInformation = {};
    int                mib[6] = {CTL_KERN, KERN_PROC2, KERN_PROC_PID, getpid(), sizeof(processInformation), 1};

    size_t informationSize = sizeof(processInformation);
    return sysctl(mib, 6, &processInformation, &informationSize, nullptr, 0) == 0 and
           informationSize == sizeof(processInformation) and (processInformation.p_flag & P_TRACED) != 0;
#elif SC_PLATFORM_OPENBSD
    struct kinfo_proc processInformation = {};
    int               mib[6] = {CTL_KERN, KERN_PROC, KERN_PROC_PID, getpid(), sizeof(processInformation), 1};

    size_t informationSize = sizeof(processInformation);
    return sysctl(mib, 6, &processInformation, &informationSize, nullptr, 0) == 0 and
           informationSize == sizeof(processInformation) and (processInformation.p_psflags & PS_TRACED) != 0;
#elif SC_PLATFORM_LINUX
    const int statusFile = open("/proc/self/status", O_RDONLY);
    if (statusFile < 0)
    {
        return false;
    }

    char          status[4096];
    const ssize_t statusLength = read(statusFile, status, sizeof(status));
    close(statusFile);
    if (statusLength <= 0)
    {
        return false;
    }

    static constexpr char TracerPrefix[] = "TracerPid:";
    for (size_t index = 0; index + sizeof(TracerPrefix) - 1 < static_cast<size_t>(statusLength); ++index)
    {
        if (memcmp(status + index, TracerPrefix, sizeof(TracerPrefix) - 1) != 0)
        {
            continue;
        }
        index += sizeof(TracerPrefix) - 1;
        while (index < static_cast<size_t>(statusLength) and (status[index] == ' ' or status[index] == '\t'))
        {
            index += 1;
        }
        return index < static_cast<size_t>(statusLength) and status[index] >= '1' and status[index] <= '9';
    }
    return false;
#else
    return false;
#endif
}
#endif

#if !SC_PLATFORM_WINDOWS
static void fiberStackGrowthSignalHandler(int signal, siginfo_t* info, void* rawContext);

static bool fiberStackGrowthSignalMatches(const struct sigaction& action)
{
    return (action.sa_flags & SA_SIGINFO) != 0 and action.sa_sigaction == fiberStackGrowthSignalHandler;
}
#endif

struct FiberStackGrowthRuntimeInternal
{
#if !SC_PLATFORM_WINDOWS
    struct sigaction previousSegmentationAction = {};
    struct sigaction previousBusAction          = {};
#endif
    size_t registeredThreads = 0;
    bool   open              = false;

    ~FiberStackGrowthRuntimeInternal() { SC_FIBERS_ASSERT_RELEASE(not open); }

    Result create()
    {
        if (open)
        {
            return Result::Error(FibersResultCategory, FibersError::InvalidState);
        }
        if (not FiberStackGrowthRuntime::isSupported())
        {
            return Result::Error(FibersResultCategory, FibersError::OperationUnsupported);
        }

        fiberStackGrowthLock();
        if (fiberStackGrowthRuntimeLoad() != nullptr)
        {
            fiberStackGrowthUnlock();
            return Result::Error(FibersResultCategory, FibersError::InvalidState);
        }
        fiberStackGrowthRuntimeStore(this);

#if !SC_PLATFORM_WINDOWS
        struct sigaction action = {};
        action.sa_sigaction     = fiberStackGrowthSignalHandler;
        // Re-enter on same-signal handler faults so handlingFault can forward them.
        action.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_NODEFER;
        sigemptyset(&action.sa_mask);
        if (sigaction(SIGSEGV, &action, &previousSegmentationAction) != 0)
        {
            fiberStackGrowthRuntimeStore(nullptr);
            fiberStackGrowthUnlock();
            return Result::Error(FibersResultCategory, FibersError::SignalHandlerInstallFailed);
        }
        if (sigaction(SIGBUS, &action, &previousBusAction) != 0)
        {
            SC_FIBERS_ASSERT_RELEASE(sigaction(SIGSEGV, &previousSegmentationAction, nullptr) == 0);
            fiberStackGrowthRuntimeStore(nullptr);
            fiberStackGrowthUnlock();
            return Result::Error(FibersResultCategory, FibersError::SignalHandlerInstallFailed);
        }
#endif
        registeredThreads = 0;
        open              = true;
        fiberStackGrowthUnlock();
        return Result(true);
    }

    Result close()
    {
        if (not open)
        {
            return Result(true);
        }

        fiberStackGrowthLock();
        if (registeredThreads != 0)
        {
            fiberStackGrowthUnlock();
            return Result::Error(FibersResultCategory, FibersError::InvalidState);
        }
#if !SC_PLATFORM_WINDOWS
        struct sigaction currentSegmentationAction = {};
        struct sigaction currentBusAction          = {};
        if (sigaction(SIGSEGV, nullptr, &currentSegmentationAction) != 0 or
            sigaction(SIGBUS, nullptr, &currentBusAction) != 0 or
            not fiberStackGrowthSignalMatches(currentSegmentationAction) or
            not fiberStackGrowthSignalMatches(currentBusAction))
        {
            fiberStackGrowthUnlock();
            return Result::Error(FibersResultCategory, FibersError::WrongOwner);
        }
        if (sigaction(SIGBUS, &previousBusAction, nullptr) != 0 or
            sigaction(SIGSEGV, &previousSegmentationAction, nullptr) != 0)
        {
            fiberStackGrowthUnlock();
            return Result::Error(FibersResultCategory, FibersError::SignalHandlerRestoreFailed);
        }
#endif
        SC_FIBERS_ASSERT_RELEASE(fiberStackGrowthRuntimeLoad() == this);
        fiberStackGrowthRuntimeStore(nullptr);
        open = false;
        fiberStackGrowthUnlock();
        return Result(true);
    }
};

struct FiberStackGrowthThreadInternal
{
    FiberStackGrowthRuntimeInternal* runtime = nullptr;
#if SC_PLATFORM_WINDOWS
    DWORD ownerThread = 0;
#else
    pthread_t ownerThread         = {};
    stack_t   previousSignalStack = {};
    void*     signalStackMemory   = nullptr;
    size_t    signalStackSize     = 0;
#endif
    bool open = false;

    ~FiberStackGrowthThreadInternal() { SC_FIBERS_ASSERT_RELEASE(not open); }

    Result create(FiberStackGrowthRuntimeInternal& newRuntime, Span<char> signalStackStorage)
    {
        if (open)
        {
            return Result::Error(FibersResultCategory, FibersError::InvalidState);
        }
        if (fiberStackGrowthThread != nullptr)
        {
            return Result::Error(FibersResultCategory, FibersError::InvalidState);
        }
#if !SC_PLATFORM_WINDOWS
        if (signalStackStorage.sizeInBytes() < FiberStackGrowthSignalStackSize)
        {
            return Result::Error(FibersResultCategory, FibersError::StorageTooSmall);
        }
#else
        (void)signalStackStorage;
#endif

        fiberStackGrowthLock();
        if (not newRuntime.open or fiberStackGrowthRuntimeLoad() != &newRuntime)
        {
            fiberStackGrowthUnlock();
            return Result::Error(FibersResultCategory, FibersError::InvalidState);
        }
        newRuntime.registeredThreads += 1;
        fiberStackGrowthUnlock();

#if SC_PLATFORM_WINDOWS
        ownerThread = GetCurrentThreadId();
#else
        stack_t signalStack = {};
        signalStack.ss_sp   = signalStackStorage.data();
        signalStack.ss_size = signalStackStorage.sizeInBytes();
        if (sigaltstack(&signalStack, &previousSignalStack) != 0)
        {
            fiberStackGrowthLock();
            SC_FIBERS_ASSERT_RELEASE(newRuntime.registeredThreads > 0);
            newRuntime.registeredThreads -= 1;
            fiberStackGrowthUnlock();
            return Result::Error(FibersResultCategory, FibersError::SignalStackInstallFailed);
        }
        ownerThread       = pthread_self();
        signalStackMemory = signalStack.ss_sp;
        signalStackSize   = signalStack.ss_size;
#endif
        runtime                = &newRuntime;
        open                   = true;
        fiberStackGrowthThread = this;
        return Result(true);
    }

    Result close()
    {
        if (not open)
        {
            return Result(true);
        }
#if SC_PLATFORM_WINDOWS
        if (ownerThread != GetCurrentThreadId())
        {
            return Result::Error(FibersResultCategory, FibersError::WrongOwner);
        }
#else
        if (not pthread_equal(ownerThread, pthread_self()))
        {
            return Result::Error(FibersResultCategory, FibersError::WrongOwner);
        }
        stack_t currentSignalStack = {};
        if (sigaltstack(nullptr, &currentSignalStack) != 0 or currentSignalStack.ss_sp != signalStackMemory or
            currentSignalStack.ss_size != signalStackSize)
        {
            return Result::Error(FibersResultCategory, FibersError::WrongOwner);
        }
        stack_t signalStackToRestore = previousSignalStack;
        if ((signalStackToRestore.ss_flags & SS_DISABLE) != 0)
        {
            signalStackToRestore.ss_size = FiberStackGrowthSignalStackSize;
        }
        if (sigaltstack(&signalStackToRestore, nullptr) != 0)
        {
            return Result::Error(FibersResultCategory, FibersError::SignalStackRestoreFailed);
        }
#endif
        SC_FIBERS_ASSERT_RELEASE(fiberStackGrowthThread == this);
        fiberStackGrowthThread = nullptr;

        fiberStackGrowthLock();
        SC_FIBERS_ASSERT_RELEASE(runtime != nullptr and runtime->registeredThreads > 0);
        runtime->registeredThreads -= 1;
        fiberStackGrowthUnlock();

        runtime = nullptr;
        open    = false;
#if SC_PLATFORM_WINDOWS
        ownerThread = 0;
#else
        ownerThread         = {};
        previousSignalStack = {};
        signalStackMemory   = nullptr;
        signalStackSize     = 0;
#endif
        return Result(true);
    }
};

#if !SC_PLATFORM_WINDOWS
static_assert(__atomic_always_lock_free(sizeof(size_t), nullptr),
              "Incremental stack accounting must remain lock-free inside the POSIX signal handler");

static void* fiberStackGrowthInterruptedStackPointer(void* rawContext)
{
#if SC_PLATFORM_OPENBSD
    [[maybe_unused]] auto* context = static_cast<const struct sigcontext*>(rawContext);
#else
    [[maybe_unused]] auto* context = static_cast<const ucontext_t*>(rawContext);
#endif
#if SC_PLATFORM_APPLE && SC_PLATFORM_ARM64
    return reinterpret_cast<void*>(context->uc_mcontext->__ss.__sp);
#elif SC_PLATFORM_APPLE && SC_PLATFORM_INTEL && SC_PLATFORM_64_BIT
    return reinterpret_cast<void*>(context->uc_mcontext->__ss.__rsp);
#elif SC_PLATFORM_LINUX && SC_PLATFORM_ARM64
    return reinterpret_cast<void*>(context->uc_mcontext.sp);
#elif SC_PLATFORM_LINUX && SC_PLATFORM_INTEL && SC_PLATFORM_64_BIT
    return reinterpret_cast<void*>(context->uc_mcontext.gregs[REG_RSP]);
#elif SC_PLATFORM_NETBSD && SC_PLATFORM_ARM64
    return reinterpret_cast<void*>(_UC_MACHINE_SP(context));
#elif SC_PLATFORM_NETBSD && defined(__x86_64__)
    // _UC_MACHINE_SP subtracts the red zone. Validate the actual interrupted RSP.
    return reinterpret_cast<void*>(context->uc_mcontext.__gregs[_REG_RSP]);
#elif SC_PLATFORM_FREEBSD && SC_PLATFORM_ARM64
    return reinterpret_cast<void*>(context->uc_mcontext.mc_gpregs.gp_sp);
#elif SC_PLATFORM_FREEBSD && defined(__x86_64__)
    return reinterpret_cast<void*>(context->uc_mcontext.mc_rsp);
#elif SC_PLATFORM_OPENBSD && SC_PLATFORM_ARM64
    return reinterpret_cast<void*>(context->sc_sp);
#elif SC_PLATFORM_OPENBSD && defined(__x86_64__)
    return reinterpret_cast<void*>(context->sc_rsp);
#else
    return nullptr;
#endif
}

static bool fiberStackGrowthTryGrow(void* faultAddress, void* stackPointer)
{
    FiberStackGrowthActiveStack& active = fiberStackGrowthActiveStack;
    if (active.stackBegin == nullptr or active.stackEnd == nullptr or active.committedBytes == nullptr or
        active.classCommittedBytes == nullptr or active.classPeakBytes == nullptr)
    {
        return false;
    }

    const size_t committedBytes = __atomic_load_n(active.committedBytes, __ATOMIC_ACQUIRE);
    const size_t stackBytes     = static_cast<size_t>(active.stackEnd - active.stackBegin);
    if (committedBytes >= stackBytes)
    {
        return false;
    }
    const size_t nextCommittedBytes =
        committedBytes + active.growthBytes < stackBytes ? committedBytes + active.growthBytes : stackBytes;
    char* committedBegin     = active.stackEnd - committedBytes;
    char* nextCommittedBegin = active.stackEnd - nextCommittedBytes;

    const size_t fault = reinterpret_cast<size_t>(faultAddress);
    const size_t stack = reinterpret_cast<size_t>(stackPointer);
    if (stack < reinterpret_cast<size_t>(active.stackBegin) or stack >= reinterpret_cast<size_t>(active.stackEnd) or
        fault < reinterpret_cast<size_t>(nextCommittedBegin) or fault >= reinterpret_cast<size_t>(committedBegin))
    {
        return false;
    }

    const size_t growthBytes = nextCommittedBytes - committedBytes;
    if (mprotect(nextCommittedBegin, growthBytes, PROT_READ | PROT_WRITE) != 0)
    {
        return false;
    }

    __atomic_store_n(active.committedBytes, nextCommittedBytes, __ATOMIC_RELEASE);
    const size_t previousClassBytes = __atomic_fetch_add(active.classCommittedBytes, growthBytes, __ATOMIC_ACQ_REL);
    const size_t currentPeak        = active.metadataBytes + previousClassBytes + growthBytes;
    size_t       peak               = __atomic_load_n(active.classPeakBytes, __ATOMIC_ACQUIRE);
    while (currentPeak > peak and not __atomic_compare_exchange_n(active.classPeakBytes, &peak, currentPeak, false,
                                                                  __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
    {}
    return true;
}

static void fiberStackGrowthSignalHandler(int signal, siginfo_t* info, void* rawContext)
{
    FiberStackGrowthActiveStack& active = fiberStackGrowthActiveStack;
    if ((signal == SIGSEGV or signal == SIGBUS) and fiberStackGrowthThread != nullptr and info != nullptr and
        active.handlingFault == 0)
    {
        active.handlingFault = 1;
        const bool grown = fiberStackGrowthTryGrow(info->si_addr, fiberStackGrowthInterruptedStackPointer(rawContext));
        active.handlingFault = 0;
        if (grown)
        {
            return;
        }
    }

    FiberStackGrowthRuntimeInternal* runtime = fiberStackGrowthRuntimeLoad();
    if (runtime == nullptr)
    {
        _exit(128 + signal);
    }

    const struct sigaction& previous =
        signal == SIGBUS ? runtime->previousBusAction : runtime->previousSegmentationAction;
    struct sigaction forwarded = previous;
    if (forwarded.sa_handler == SIG_IGN)
    {
        forwarded            = {};
        forwarded.sa_handler = SIG_DFL;
        sigemptyset(&forwarded.sa_mask);
    }
    if (sigaction(signal, &forwarded, nullptr) != 0)
    {
        _exit(128 + signal);
    }
}
#endif

static_assert(sizeof(FiberStackGrowthRuntimeInternal) <= FiberStackGrowthRuntimeDefinition::Default,
              "Increase FiberStackGrowthRuntimeDefinition opaque storage size");
static_assert(sizeof(FiberStackGrowthThreadInternal) <= FiberStackGrowthThreadDefinition::Default,
              "Increase FiberStackGrowthThreadDefinition opaque storage size");

template <>
void FiberStackGrowthRuntimeOpaque::construct(Handle& buffer)
{
    placementNew(buffer.reinterpret_as<Object>());
}

template <>
void FiberStackGrowthRuntimeOpaque::destruct(Object& obj)
{
    obj.~Object();
}

template <>
void FiberStackGrowthThreadOpaque::construct(Handle& buffer)
{
    placementNew(buffer.reinterpret_as<Object>());
}

template <>
void FiberStackGrowthThreadOpaque::destruct(Object& obj)
{
    obj.~Object();
}

struct FiberVirtualStackInternal
{
    FiberVirtualMemory virtualMemory;
    Span<char>         stackMemory;
    size_t             guardBytes  = 0;
    size_t             activeTasks = 0;

    ~FiberVirtualStackInternal() { release(); }

    Result reserve(const FiberVirtualStackOptions& options)
    {
        if (virtualMemory.data() != nullptr)
        {
            return Result::Error(FibersResultCategory, FibersError::InvalidState);
        }
        if (options.usableSizeInBytes < FiberStackMinimumSize)
        {
            return Result::Error(FibersResultCategory, FibersError::StorageTooSmall);
        }

        const size_t usableBytes = FiberVirtualMemory::roundUpToPageSize(options.usableSizeInBytes);
        const size_t guardSize   = options.guardPage ? FiberVirtualMemory::getPageSize() : 0;
        const size_t totalBytes  = usableBytes + guardSize;

        if (not virtualMemory.reserve(totalBytes))
        {
            return Result::Error(FibersResultCategory, FibersError::MemoryReservationFailed);
        }
        if (not virtualMemory.commit(totalBytes))
        {
            virtualMemory.release();
            return Result::Error(FibersResultCategory, FibersError::MemoryCommitFailed);
        }
        if (guardSize > 0)
        {
            Result protectResult = fiberProtectNoAccess(virtualMemory.data(), guardSize);
            if (not protectResult)
            {
                virtualMemory.release();
                return protectResult;
            }
        }

        guardBytes  = guardSize;
        stackMemory = {static_cast<char*>(virtualMemory.data()) + guardSize, usableBytes};
        return Result(true);
    }

    void release()
    {
        SC_FIBERS_ASSERT_RELEASE(activeTasks == 0);
        stackMemory = {};
        guardBytes  = 0;
        virtualMemory.release();
    }

    void acquireStack() { activeTasks += 1; }

    void releaseStack()
    {
        SC_FIBERS_ASSERT_RELEASE(activeTasks > 0);
        activeTasks -= 1;
    }

    bool isReserved() const { return virtualMemory.data() != nullptr; }
};

static_assert(sizeof(FiberVirtualStackInternal) <= FiberVirtualStackDefinition::Default,
              "Increase FiberVirtualStackDefinition opaque storage size");

static size_t fiberSchedulerLock(volatile int32_t& lockValue)
{
    size_t spinRetries = 0;
#if SC_PLATFORM_WINDOWS
    while (InterlockedCompareExchange(reinterpret_cast<volatile long*>(&lockValue), 1, 0) != 0)
    {
        spinRetries += 1;
    }
#else
    int32_t expected = 0;
    while (not __atomic_compare_exchange_n(&lockValue, &expected, 1, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
    {
        spinRetries += 1;
        expected = 0;
    }
#endif
    return spinRetries;
}

static void fiberSchedulerUnlock(volatile int32_t& lockValue)
{
#if SC_PLATFORM_WINDOWS
    InterlockedExchange(reinterpret_cast<volatile long*>(&lockValue), 0);
#else
    __atomic_store_n(&lockValue, 0, __ATOMIC_RELEASE);
#endif
}

static int32_t fiberTaskStatusRawLoad(const volatile int32_t& status)
{
#if SC_PLATFORM_WINDOWS
    return static_cast<int32_t>(
        InterlockedCompareExchange(reinterpret_cast<volatile long*>(const_cast<volatile int32_t*>(&status)), 0, 0));
#else
    return __atomic_load_n(&status, __ATOMIC_ACQUIRE);
#endif
}

static constexpr int32_t FiberTaskStatusSuspending = static_cast<int32_t>(FiberTaskStatus::Completed) + 1;
static constexpr int32_t FiberTaskStatusPublishing = FiberTaskStatusSuspending + 1;

static FiberTaskStatus fiberTaskStatusLoad(const volatile int32_t& status)
{
    const int32_t rawStatus = fiberTaskStatusRawLoad(status);
    if (rawStatus == FiberTaskStatusSuspending)
    {
        return FiberTaskStatus::Running;
    }
    return rawStatus == FiberTaskStatusPublishing ? FiberTaskStatus::Invalid : static_cast<FiberTaskStatus>(rawStatus);
}

static void fiberTaskStatusStore(volatile int32_t& status, FiberTaskStatus desired)
{
#if SC_PLATFORM_WINDOWS
    InterlockedExchange(reinterpret_cast<volatile long*>(&status), static_cast<long>(desired));
#else
    __atomic_store_n(&status, static_cast<int32_t>(desired), __ATOMIC_RELEASE);
#endif
}

static bool fiberTaskStatusCompareExchangeSuspending(volatile int32_t& status)
{
#if SC_PLATFORM_WINDOWS
    return InterlockedCompareExchange(reinterpret_cast<volatile long*>(&status), FiberTaskStatusSuspending,
                                      static_cast<long>(FiberTaskStatus::Running)) ==
           static_cast<long>(FiberTaskStatus::Running);
#else
    int32_t expected = static_cast<int32_t>(FiberTaskStatus::Running);
    return __atomic_compare_exchange_n(&status, &expected, FiberTaskStatusSuspending, false, __ATOMIC_ACQ_REL,
                                       __ATOMIC_ACQUIRE);
#endif
}

static bool fiberTaskStatusIsSuspending(const volatile int32_t& status)
{
    return fiberTaskStatusRawLoad(status) == FiberTaskStatusSuspending;
}

static bool fiberTaskStatusCompareExchange(volatile int32_t& status, FiberTaskStatus expected, FiberTaskStatus desired)
{
#if SC_PLATFORM_WINDOWS
    return InterlockedCompareExchange(reinterpret_cast<volatile long*>(&status), static_cast<long>(desired),
                                      static_cast<long>(expected)) == static_cast<long>(expected);
#else
    int32_t expectedValue = static_cast<int32_t>(expected);
    return __atomic_compare_exchange_n(&status, &expectedValue, static_cast<int32_t>(desired), false, __ATOMIC_ACQ_REL,
                                       __ATOMIC_ACQUIRE);
#endif
}

static bool fiberTaskStatusReserveForSpawn(volatile int32_t& status, FiberTaskStatus& previousStatus)
{
    previousStatus = fiberTaskStatusLoad(status);
    if (previousStatus != FiberTaskStatus::Invalid and previousStatus != FiberTaskStatus::Completed)
    {
        return false;
    }
#if SC_PLATFORM_WINDOWS
    return InterlockedCompareExchange(reinterpret_cast<volatile long*>(&status), FiberTaskStatusPublishing,
                                      static_cast<long>(previousStatus)) == static_cast<long>(previousStatus);
#else
    int32_t expected = static_cast<int32_t>(previousStatus);
    return __atomic_compare_exchange_n(&status, &expected, FiberTaskStatusPublishing, false, __ATOMIC_ACQ_REL,
                                       __ATOMIC_ACQUIRE);
#endif
}

static bool fiberTaskCancellationLoad(const volatile bool& requested)
{
#if SC_PLATFORM_WINDOWS && (SC_COMPILER_MSVC || SC_COMPILER_CLANG_CL)
    return _InterlockedCompareExchange8(reinterpret_cast<volatile char*>(const_cast<volatile bool*>(&requested)), 0,
                                        0) != 0;
#else
    return __atomic_load_n(&requested, __ATOMIC_ACQUIRE);
#endif
}

static void fiberTaskCancellationStore(volatile bool& requested, bool desired)
{
#if SC_PLATFORM_WINDOWS && (SC_COMPILER_MSVC || SC_COMPILER_CLANG_CL)
    (void)_InterlockedExchange8(reinterpret_cast<volatile char*>(&requested), static_cast<char>(desired));
#else
    __atomic_store_n(&requested, desired, __ATOMIC_RELEASE);
#endif
}

struct FiberAvailabilityQueue
{
    using Predicate = bool (*)(const void* owner);

    struct WaitNode
    {
        FiberCounter    counter;
        FiberScheduler* scheduler = nullptr;
        WaitNode*       next      = nullptr;
        bool            notified  = false;
    };

    WaitNode*                head = nullptr;
    WaitNode*                tail = nullptr;
    mutable volatile int32_t lock = 0;

    ~FiberAvailabilityQueue()
    {
        SC_FIBERS_ASSERT_RELEASE(head == nullptr);
        SC_FIBERS_ASSERT_RELEASE(tail == nullptr);
    }

    Result wait(FiberScheduler& scheduler, Predicate predicate, const void* owner)
    {
        WaitNode node;
        node.scheduler = &scheduler;
        scheduler.add(node.counter);

        fiberSchedulerLock(lock);
        if (predicate(owner))
        {
            fiberSchedulerUnlock(lock);
            SC_FIBERS_TRUST_RESULT(scheduler.done(node.counter));
            return Result(true);
        }
        pushUnlocked(node);
        fiberSchedulerUnlock(lock);

        Result waitResult = scheduler.wait(node.counter);
        fiberSchedulerLock(lock);
        if (not waitResult and not node.notified)
        {
            SC_FIBERS_ASSERT_RELEASE(removeUnlocked(node));
            fiberSchedulerUnlock(lock);
            SC_FIBERS_TRUST_RESULT(scheduler.done(node.counter));
            return waitResult;
        }
        fiberSchedulerUnlock(lock);

        if (not waitResult)
        {
            SC_TRY(notifyOneIfAvailable(predicate, owner));
        }
        return waitResult;
    }

    Result notifyOneIfAvailable(Predicate predicate, const void* owner)
    {
        fiberSchedulerLock(lock);
        WaitNode* node = predicate(owner) ? popUnlocked() : nullptr;
        if (node != nullptr)
        {
            node->notified = true;
        }
        fiberSchedulerUnlock(lock);
        return node != nullptr ? node->scheduler->done(node->counter) : Result(true);
    }

    void pushUnlocked(WaitNode& node)
    {
        node.next = nullptr;
        if (tail == nullptr)
        {
            head = &node;
            tail = &node;
        }
        else
        {
            tail->next = &node;
            tail       = &node;
        }
    }

    WaitNode* popUnlocked()
    {
        WaitNode* node = head;
        if (node == nullptr)
        {
            return nullptr;
        }
        head       = node->next;
        node->next = nullptr;
        if (head == nullptr)
        {
            tail = nullptr;
        }
        return node;
    }

    bool removeUnlocked(WaitNode& node)
    {
        WaitNode* previous = nullptr;
        WaitNode* current  = head;
        while (current != nullptr)
        {
            WaitNode* next = current->next;
            if (current == &node)
            {
                if (previous == nullptr)
                {
                    head = next;
                }
                else
                {
                    previous->next = next;
                }
                if (tail == &node)
                {
                    tail = previous;
                }
                node.next = nullptr;
                return true;
            }
            previous = current;
            current  = next;
        }
        return false;
    }

    bool hasWaitersUnlocked() const { return head != nullptr; }
};

static size_t fiberStackCommitLoad(const volatile size_t& value)
{
#if SC_PLATFORM_WINDOWS && SC_PLATFORM_64_BIT
    return static_cast<size_t>(InterlockedCompareExchange64(
        reinterpret_cast<volatile long long*>(const_cast<volatile size_t*>(&value)), 0, 0));
#elif SC_PLATFORM_WINDOWS
    return static_cast<size_t>(
        InterlockedCompareExchange(reinterpret_cast<volatile long*>(const_cast<volatile size_t*>(&value)), 0, 0));
#else
    return __atomic_load_n(&value, __ATOMIC_ACQUIRE);
#endif
}

static void fiberStackCommitStore(volatile size_t& value, size_t newValue)
{
#if SC_PLATFORM_WINDOWS && SC_PLATFORM_64_BIT
    InterlockedExchange64(reinterpret_cast<volatile long long*>(&value), static_cast<long long>(newValue));
#elif SC_PLATFORM_WINDOWS
    InterlockedExchange(reinterpret_cast<volatile long*>(&value), static_cast<long>(newValue));
#else
    __atomic_store_n(&value, newValue, __ATOMIC_RELEASE);
#endif
}

static size_t fiberStackCommitFetchAdd(volatile size_t& value, size_t amount)
{
#if SC_PLATFORM_WINDOWS && SC_PLATFORM_64_BIT
    return static_cast<size_t>(
        InterlockedExchangeAdd64(reinterpret_cast<volatile long long*>(&value), static_cast<long long>(amount)));
#elif SC_PLATFORM_WINDOWS
    return static_cast<size_t>(
        InterlockedExchangeAdd(reinterpret_cast<volatile long*>(&value), static_cast<long>(amount)));
#else
    return __atomic_fetch_add(&value, amount, __ATOMIC_ACQ_REL);
#endif
}

static size_t fiberStackCommitFetchSub(volatile size_t& value, size_t amount)
{
#if SC_PLATFORM_WINDOWS && SC_PLATFORM_64_BIT
    return static_cast<size_t>(
        InterlockedExchangeAdd64(reinterpret_cast<volatile long long*>(&value), -static_cast<long long>(amount)));
#elif SC_PLATFORM_WINDOWS
    return static_cast<size_t>(
        InterlockedExchangeAdd(reinterpret_cast<volatile long*>(&value), -static_cast<long>(amount)));
#else
    return __atomic_fetch_sub(&value, amount, __ATOMIC_ACQ_REL);
#endif
}

static bool fiberStackCommitCompareExchange(volatile size_t& value, size_t& expected, size_t desired)
{
#if SC_PLATFORM_WINDOWS && SC_PLATFORM_64_BIT
    const size_t observed = static_cast<size_t>(
        InterlockedCompareExchange64(reinterpret_cast<volatile long long*>(&value), static_cast<long long>(desired),
                                     static_cast<long long>(expected)));
#elif SC_PLATFORM_WINDOWS
    const size_t observed = static_cast<size_t>(InterlockedCompareExchange(
        reinterpret_cast<volatile long*>(&value), static_cast<long>(desired), static_cast<long>(expected)));
#else
    return __atomic_compare_exchange_n(&value, &expected, desired, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
#endif
#if SC_PLATFORM_WINDOWS
    if (observed == expected)
    {
        return true;
    }
    expected = observed;
    return false;
#endif
}

struct FiberStackClassInternal
{
    enum class StackState : uint8_t
    {
        Free,
        Acquired,
        GrowthPrepared,
    };

    FiberVirtualMemory virtualMemory;
    StackState*        stackStates         = nullptr;
    size_t*            freeStackNext       = nullptr;
    size_t*            stackCommittedSizes = nullptr;

    FiberAvailabilityQueue availabilityQueue;
    FiberTaskPool*         boundPool = nullptr;

    size_t metadataBytes       = 0;
    size_t stackBytes          = 0;
    size_t guardBytes          = 0;
    size_t slotStrideBytes     = 0;
    size_t maxStacks           = 0;
    size_t nextFreeStack       = 0;
    size_t activeStacks        = 0;
    size_t peakActiveStacks    = 0;
    size_t committedStackBytes = 0;
    size_t peakCommittedBytes  = 0;
    size_t peakHighWaterBytes  = 0;
    size_t initialCommitBytes  = 0;
    size_t growthCommitBytes   = 0;

    FiberStackCommitMode commitMode         = FiberStackCommitMode::Full;
    bool                 highWaterAvailable = false;

    ~FiberStackClassInternal() { release(); }

    Result reserve(const FiberStackClassOptions& options)
    {
        if (isReserved())
        {
            return Result::Error(FibersResultCategory, FibersError::InvalidState);
        }
        if (options.stackSizeInBytes < FiberStackMinimumSize)
        {
            return Result::Error(FibersResultCategory, FibersError::StorageTooSmall);
        }
        if (options.maxStacks == 0)
        {
            return Result::Error(FibersResultCategory, FibersError::InvalidConfiguration);
        }

        stackBytes = FiberVirtualMemory::roundUpToPageSize(options.stackSizeInBytes);
        if (options.commitMode == FiberStackCommitMode::Incremental)
        {
            if (not FiberStackGrowthRuntime::isSupported())
            {
                resetMetadata();
                return Result::Error(FibersResultCategory, FibersError::OperationUnsupported);
            }
            if (options.initialCommitSizeInBytes == 0 or options.growthCommitSizeInBytes == 0)
            {
                resetMetadata();
                return Result::Error(FibersResultCategory, FibersError::InvalidConfiguration);
            }
            initialCommitBytes = FiberVirtualMemory::roundUpToPageSize(options.initialCommitSizeInBytes);
            growthCommitBytes  = FiberVirtualMemory::roundUpToPageSize(options.growthCommitSizeInBytes);
#if SC_PLATFORM_WINDOWS
            const size_t minimumGrowthCommitBytes = 2 * FiberVirtualMemory::getPageSize();
            if (growthCommitBytes < minimumGrowthCommitBytes)
            {
                growthCommitBytes = minimumGrowthCommitBytes;
            }
#endif
            if (initialCommitBytes > stackBytes or growthCommitBytes > stackBytes)
            {
                resetMetadata();
                return Result::Error(FibersResultCategory, FibersError::InvalidConfiguration);
            }
        }
        else if (options.commitMode == FiberStackCommitMode::Full)
        {
            if (options.initialCommitSizeInBytes != 0 or options.growthCommitSizeInBytes != 0)
            {
                resetMetadata();
                return Result::Error(FibersResultCategory, FibersError::InvalidConfiguration);
            }
            initialCommitBytes = stackBytes;
            growthCommitBytes  = stackBytes;
        }
        else
        {
            resetMetadata();
            return Result::Error(FibersResultCategory, FibersError::InvalidConfiguration);
        }
        commitMode = options.commitMode;

        const size_t freeStackOffset      = alignSize(options.maxStacks, alignof(size_t));
        const size_t committedStackOffset = freeStackOffset + options.maxStacks * sizeof(size_t);
        metadataBytes =
            FiberVirtualMemory::roundUpToPageSize(committedStackOffset + options.maxStacks * sizeof(size_t));
        guardBytes      = options.guardPage ? FiberVirtualMemory::getPageSize() : 0;
        slotStrideBytes = guardBytes + stackBytes;
        maxStacks       = options.maxStacks;

        const size_t totalBytes = metadataBytes + slotStrideBytes * maxStacks;
        if (not virtualMemory.reserve(totalBytes, metadataBytes))
        {
            resetMetadata();
            return Result::Error(FibersResultCategory, FibersError::MemoryReservationFailed);
        }
        if (not virtualMemory.commit(metadataBytes))
        {
            virtualMemory.release();
            resetMetadata();
            return Result::Error(FibersResultCategory, FibersError::MemoryCommitFailed);
        }
        peakCommittedBytes = metadataBytes;

        stackStates   = static_cast<StackState*>(virtualMemory.data());
        freeStackNext = reinterpret_cast<size_t*>(static_cast<char*>(virtualMemory.data()) + freeStackOffset);
        stackCommittedSizes =
            reinterpret_cast<size_t*>(static_cast<char*>(virtualMemory.data()) + committedStackOffset);
        nextFreeStack = 0;
        for (size_t idx = 0; idx < maxStacks; ++idx)
        {
            stackStates[idx]         = StackState::Free;
            freeStackNext[idx]       = idx + 1 < maxStacks ? idx + 1 : maxStacks;
            stackCommittedSizes[idx] = 0;
        }
        return Result(true);
    }

    Result acquire(FiberStack& outStack)
    {
        fiberSchedulerLock(availabilityQueue.lock);
        if (not isReserved())
        {
            fiberSchedulerUnlock(availabilityQueue.lock);
            return Result::Error(FibersResultCategory, FibersError::InvalidState);
        }
        if (nextFreeStack == maxStacks)
        {
            fiberSchedulerUnlock(availabilityQueue.lock);
            return Result::Error(FibersResultCategory, FibersError::SlotUnavailable);
        }

        const size_t index     = nextFreeStack;
        nextFreeStack          = freeStackNext[index];
        Span<char> stackMemory = slotMemory(index);
        Result     commitResult =
            fiberCommitReadWrite(stackMemory.data() + stackBytes - initialCommitBytes, initialCommitBytes);
        if (not commitResult)
        {
            freeStackNext[index] = nextFreeStack;
            nextFreeStack        = index;
            fiberSchedulerUnlock(availabilityQueue.lock);
            return commitResult;
        }
        stackStates[index] = StackState::Acquired;
        fiberStackCommitStore(stackCommittedSizes[index], initialCommitBytes);
        activeStacks += 1;
        fiberStackCommitFetchAdd(committedStackBytes, initialCommitBytes);
        if (activeStacks > peakActiveStacks)
        {
            peakActiveStacks = activeStacks;
        }
        updatePeakCommittedBytes();
        outStack = FiberStack(stackMemory, nullptr, SC_PLATFORM_OPENBSD);
        if (highWaterAvailable)
        {
            committedMemory(index).fillHighWaterMark();
        }
        fiberSchedulerUnlock(availabilityQueue.lock);
        return Result(true);
    }

    Result releaseStack(FiberStack& stack)
    {
        fiberSchedulerLock(availabilityQueue.lock);
        const size_t index = indexOf(stack);
        if (index >= maxStacks)
        {
            fiberSchedulerUnlock(availabilityQueue.lock);
            return Result::Error(FibersResultCategory, FibersError::WrongOwner);
        }
        if (stackStates[index] == StackState::Free)
        {
            fiberSchedulerUnlock(availabilityQueue.lock);
            return Result::Error(FibersResultCategory, FibersError::InvalidState);
        }
        const StackState previousState = stackStates[index];
        stackStates[index]             = StackState::Free;
        if (highWaterAvailable)
        {
            updatePeakHighWater(stackHighWaterUsedBytes(index));
        }
        const size_t committedBytes = fiberStackCommitLoad(stackCommittedSizes[index]);
        Result       decommitResult =
            fiberDecommitNoAccess(slotMemory(index).data() + stackBytes - committedBytes, committedBytes);
        if (not decommitResult)
        {
            stackStates[index] = previousState;
            fiberSchedulerUnlock(availabilityQueue.lock);
            return decommitResult;
        }
        SC_FIBERS_ASSERT_RELEASE(activeStacks > 0);
        activeStacks -= 1;
        const size_t previousCommittedBytes = fiberStackCommitFetchSub(committedStackBytes, committedBytes);
        SC_FIBERS_ASSERT_RELEASE(previousCommittedBytes >= committedBytes);
        fiberStackCommitStore(stackCommittedSizes[index], 0);
        freeStackNext[index] = nextFreeStack;
        nextFreeStack        = index;
        stack                = FiberStack({});
        fiberSchedulerUnlock(availabilityQueue.lock);
        return availabilityQueue.notifyOneIfAvailable(hasAvailableSlot, this);
    }

    Result waitForAvailableSlot(FiberScheduler& scheduler)
    {
        if (not isReserved())
        {
            return Result::Error(FibersResultCategory, FibersError::InvalidState);
        }
        return availabilityQueue.wait(scheduler, hasAvailableSlot, this);
    }

    Result bind(FiberTaskPool& pool)
    {
        fiberSchedulerLock(availabilityQueue.lock);
        if (not isReserved() or activeStacks != 0 or boundPool != nullptr)
        {
            fiberSchedulerUnlock(availabilityQueue.lock);
            return Result::Error(FibersResultCategory, FibersError::InvalidState);
        }
        boundPool = &pool;
        fiberSchedulerUnlock(availabilityQueue.lock);
        return Result(true);
    }

    Result unbind(FiberTaskPool& pool)
    {
        fiberSchedulerLock(availabilityQueue.lock);
        if (boundPool != &pool or activeStacks != 0 or availabilityQueue.hasWaitersUnlocked())
        {
            fiberSchedulerUnlock(availabilityQueue.lock);
            return Result::Error(FibersResultCategory, FibersError::InvalidState);
        }
        boundPool = nullptr;
        fiberSchedulerUnlock(availabilityQueue.lock);
        return Result(true);
    }

    void release()
    {
        fiberSchedulerLock(availabilityQueue.lock);
        SC_FIBERS_ASSERT_RELEASE(activeStacks == 0);
        SC_FIBERS_ASSERT_RELEASE(not availabilityQueue.hasWaitersUnlocked());
        SC_FIBERS_ASSERT_RELEASE(boundPool == nullptr);
        virtualMemory.release();
        resetMetadata();
        fiberSchedulerUnlock(availabilityQueue.lock);
    }

    void fillHighWaterMarks()
    {
        SC_FIBERS_ASSERT_RELEASE(activeStacks == 0);
        peakHighWaterBytes = 0;
        highWaterAvailable = true;
    }

    void diagnostics(FiberStackClassDiagnostics& outDiagnostics) const
    {
        fiberSchedulerLock(availabilityQueue.lock);
        outDiagnostics.capacity                 = maxStacks;
        outDiagnostics.activeStacks             = activeStacks;
        outDiagnostics.peakActiveStacks         = peakActiveStacks;
        outDiagnostics.stackSizeInBytes         = stackBytes;
        outDiagnostics.guardSizeInBytes         = guardBytes;
        outDiagnostics.reservedSizeBytes        = virtualMemory.capacity();
        outDiagnostics.committedSizeBytes       = metadataBytes + fiberStackCommitLoad(committedStackBytes);
        outDiagnostics.peakCommittedBytes       = fiberStackCommitLoad(peakCommittedBytes);
        outDiagnostics.highWaterUsedBytes       = highWaterAvailable ? highWaterUsedBytes() : 0;
        outDiagnostics.commitMode               = commitMode;
        outDiagnostics.initialCommitSizeInBytes = initialCommitBytes;
        outDiagnostics.growthCommitSizeInBytes  = growthCommitBytes;
        fiberSchedulerUnlock(availabilityQueue.lock);
    }

    bool isReserved() const { return virtualMemory.data() != nullptr; }

    static bool hasAvailableSlot(const void* owner)
    {
        const FiberStackClassInternal& self = *static_cast<const FiberStackClassInternal*>(owner);
        return self.isReserved() and self.activeStacks < self.maxStacks;
    }

    bool owns(const FiberStack& stack) const { return indexOf(stack) < maxStacks; }

    Span<char> slotMemory(size_t index) const { return {static_cast<char*>(slotBase(index)) + guardBytes, stackBytes}; }

    FiberStack committedMemory(size_t index) const
    {
        Span<char>   memory         = slotMemory(index);
        const size_t committedBytes = fiberStackCommitLoad(stackCommittedSizes[index]);
        return FiberStack({memory.data() + stackBytes - committedBytes, committedBytes});
    }

    size_t stackHighWaterUsedBytes(size_t index) const
    {
        const size_t committedBytes = fiberStackCommitLoad(stackCommittedSizes[index]);
        if (commitMode == FiberStackCommitMode::Incremental and committedBytes > initialCommitBytes)
        {
            return committedBytes;
        }
        Span<char> memory = slotMemory(index);
        return FiberStack({memory.data() + stackBytes - committedBytes, committedBytes}).highWaterUsedBytes();
    }

    Result publishExecution(Span<char> memory, FiberContext& context, bool& outPublished)
    {
        outPublished = false;
        if (commitMode != FiberStackCommitMode::Incremental)
        {
            return Result(true);
        }

        if (fiberStackGrowthThread == nullptr or fiberStackGrowthThread->runtime != fiberStackGrowthRuntimeLoad())
        {
            return Result::Error(FibersResultCategory, FibersError::InvalidState);
        }
        SC_FIBERS_ASSERT_RELEASE(fiberStackGrowthActiveStack.stackBegin == nullptr);
        FiberStack   stack(memory);
        const size_t index = indexOf(stack);
#if SC_PLATFORM_WINDOWS
        fiberSchedulerLock(availabilityQueue.lock);
        SC_FIBERS_ASSERT_RELEASE(index < maxStacks and stackStates[index] != StackState::Free);
        if (stackStates[index] == StackState::Acquired)
        {
            const size_t committedBytes = fiberStackCommitLoad(stackCommittedSizes[index]);
            const size_t nextCommittedBytes =
                committedBytes + growthCommitBytes < stackBytes ? committedBytes + growthCommitBytes : stackBytes;
            if (nextCommittedBytes > committedBytes)
            {
                char*        committedBegin     = memory.data() + stackBytes - committedBytes;
                char*        nextCommittedBegin = memory.data() + stackBytes - nextCommittedBytes;
                const size_t growthBytes        = nextCommittedBytes - committedBytes;
                if (VirtualAlloc(nextCommittedBegin, growthBytes, MEM_COMMIT, PAGE_READWRITE) == nullptr)
                {
                    fiberSchedulerUnlock(availabilityQueue.lock);
                    return Result::Error(FibersResultCategory, FibersError::StackGrowthPreparationFailed);
                }
                DWORD previousProtection = 0;
                if (VirtualProtect(committedBegin - FiberVirtualMemory::getPageSize(),
                                   FiberVirtualMemory::getPageSize(), PAGE_READWRITE | PAGE_GUARD,
                                   &previousProtection) == FALSE)
                {
                    SC_FIBERS_ASSERT_RELEASE(VirtualFree(nextCommittedBegin, growthBytes, MEM_DECOMMIT) != FALSE);
                    fiberSchedulerUnlock(availabilityQueue.lock);
                    return Result::Error(FibersResultCategory, FibersError::StackGuardPreparationFailed);
                }
                fiberStackCommitStore(stackCommittedSizes[index], nextCommittedBytes);
                fiberStackCommitFetchAdd(committedStackBytes, growthBytes);
                updatePeakCommittedBytes();
            }
            stackStates[index] = StackState::GrowthPrepared;
        }
        fiberSchedulerUnlock(availabilityQueue.lock);
#else
        SC_FIBERS_ASSERT_RELEASE(index < maxStacks and stackStates[index] != StackState::Free);
#endif

        FiberStackGrowthActiveStack active;
        active.stackBegin          = memory.data();
        active.stackEnd            = memory.data() + memory.sizeInBytes();
        active.committedBytes      = &stackCommittedSizes[index];
        active.classCommittedBytes = &committedStackBytes;
        active.classPeakBytes      = &peakCommittedBytes;
        active.metadataBytes       = metadataBytes;
        active.growthBytes         = growthCommitBytes;
#if SC_PLATFORM_WINDOWS
#if defined(_M_ARM64)
        context.platform.stackBase = active.stackEnd;
        // Keep StackLimit on the guard; the lowest committed page is reserved for native exception dispatch.
        context.platform.stackLimit =
            active.stackEnd - fiberStackCommitLoad(*active.committedBytes) + FiberVirtualMemory::getPageSize();
#else
        (void)context;
        NT_TIB& threadStack       = *reinterpret_cast<NT_TIB*>(NtCurrentTeb());
        active.previousStackBase  = threadStack.StackBase;
        active.previousStackLimit = threadStack.StackLimit;
        threadStack.StackBase     = active.stackEnd;
        // Keep StackLimit on the guard; the lowest committed page is reserved for native exception dispatch.
        threadStack.StackLimit =
            active.stackEnd - fiberStackCommitLoad(*active.committedBytes) + FiberVirtualMemory::getPageSize();
#endif
#else
        (void)context;
#endif
        fiberStackGrowthActiveStack = active;
        outPublished                = true;
        return Result(true);
    }

    void clearExecution(FiberContext& context)
    {
#if SC_PLATFORM_WINDOWS
        FiberStackGrowthActiveStack& active = fiberStackGrowthActiveStack;
#if defined(_M_ARM64)
        char* finalStackLimit = static_cast<char*>(context.platform.stackLimit);
#else
        (void)context;
        NT_TIB& threadStack     = *reinterpret_cast<NT_TIB*>(NtCurrentTeb());
        char*   finalStackLimit = static_cast<char*>(threadStack.StackLimit);
#endif
        const size_t committedBytes = fiberStackCommitLoad(*active.committedBytes);
        char*        committedBegin = active.stackEnd - committedBytes;
        if (finalStackLimit < committedBegin and finalStackLimit >= active.stackBegin)
        {
            const size_t growthBytes = static_cast<size_t>(committedBegin - finalStackLimit);
            fiberStackCommitStore(*active.committedBytes, committedBytes + growthBytes);
            const size_t previousClassBytes = fiberStackCommitFetchAdd(*active.classCommittedBytes, growthBytes);
            const size_t currentPeak        = active.metadataBytes + previousClassBytes + growthBytes;
            size_t       peak               = fiberStackCommitLoad(*active.classPeakBytes);
            while (currentPeak > peak and
                   not fiberStackCommitCompareExchange(*active.classPeakBytes, peak, currentPeak))
            {}
        }
#if !defined(_M_ARM64)
        threadStack.StackBase  = active.previousStackBase;
        threadStack.StackLimit = active.previousStackLimit;
#endif
#else
        (void)context;
        SC_FIBERS_ASSERT_RELEASE(fiberStackGrowthActiveStack.handlingFault == 0);
#endif
        fiberStackGrowthActiveStack = {};
    }

    void* slotBase(size_t index) const
    {
        return static_cast<char*>(const_cast<void*>(virtualMemory.data())) + metadataBytes + slotStrideBytes * index;
    }

    size_t indexOf(const FiberStack& stack) const
    {
        if (not isReserved() or stack.memory().data() == nullptr)
        {
            return maxStacks;
        }

        const char* memoryData = static_cast<const char*>(virtualMemory.data());
        const char* stackData  = stack.memory().data();
        const char* firstSlot  = memoryData + metadataBytes;
        const char* end        = firstSlot + slotStrideBytes * maxStacks;
        if (stackData < firstSlot or stackData >= end)
        {
            return maxStacks;
        }

        const size_t offset = static_cast<size_t>(stackData - firstSlot);
        const size_t index  = offset / slotStrideBytes;
        if (index >= maxStacks)
        {
            return maxStacks;
        }
        return stackData == static_cast<const char*>(slotBase(index)) + guardBytes ? index : maxStacks;
    }

    size_t highWaterUsedBytes() const
    {
        size_t highWater = peakHighWaterBytes;
        for (size_t idx = 0; idx < maxStacks; ++idx)
        {
            if (stackStates[idx] == StackState::Free)
            {
                continue;
            }
            const size_t usedBytes = stackHighWaterUsedBytes(idx);
            if (usedBytes > highWater)
            {
                highWater = usedBytes;
            }
        }
        return highWater;
    }

    void updatePeakCommittedBytes()
    {
        const size_t currentCommittedBytes = metadataBytes + fiberStackCommitLoad(committedStackBytes);
        size_t       peak                  = fiberStackCommitLoad(peakCommittedBytes);
        while (currentCommittedBytes > peak and
               not fiberStackCommitCompareExchange(peakCommittedBytes, peak, currentCommittedBytes))
        {}
    }

    void updatePeakHighWater(size_t usedBytes)
    {
        if (not highWaterAvailable)
        {
            return;
        }
        if (usedBytes > peakHighWaterBytes)
        {
            peakHighWaterBytes = usedBytes;
        }
    }

    void resetMetadata()
    {
        stackStates         = nullptr;
        freeStackNext       = nullptr;
        stackCommittedSizes = nullptr;
        metadataBytes       = 0;
        stackBytes          = 0;
        guardBytes          = 0;
        slotStrideBytes     = 0;
        maxStacks           = 0;
        nextFreeStack       = 0;
        activeStacks        = 0;
        peakActiveStacks    = 0;
        committedStackBytes = 0;
        peakCommittedBytes  = 0;
        peakHighWaterBytes  = 0;
        initialCommitBytes  = 0;
        growthCommitBytes   = 0;
        commitMode          = FiberStackCommitMode::Full;
        highWaterAvailable  = false;
        boundPool           = nullptr;
    }
};

static_assert(sizeof(FiberStackClassInternal) <= FiberStackClassDefinition::Default,
              "Increase FiberStackClassDefinition opaque storage size");

template <>
void FiberVirtualStackOpaque::construct(Handle& buffer)
{
    placementNew(buffer.reinterpret_as<Object>());
}

template <>
void FiberVirtualStackOpaque::destruct(Object& obj)
{
    obj.~Object();
}

template <>
void FiberStackClassOpaque::construct(Handle& buffer)
{
    placementNew(buffer.reinterpret_as<Object>());
}

template <>
void FiberStackClassOpaque::destruct(Object& obj)
{
    obj.~Object();
}

void fiberContextEnter(FiberContextEntry entry, void* userData)
{
    fiberContextFinishSwitch(nullptr);
    entry(userData);
    fiberContextReturned();
}

namespace
{
#if SC_COMPILER_FILC
static thread_local char fiberContextThreadIdentity;

#if defined(__GLIBC__)
static thread_local FiberContext* fiberContextStarting = nullptr;

static void fiberContextRuntimeEntry()
{
    FiberContext* context = fiberContextStarting;
    SC_FIBERS_ASSERT_RELEASE(context != nullptr);
    fiberContextStarting = nullptr;
    fiberContextEnter(context->platform.entry, context->platform.userData);
}
#endif
#elif SC_PLATFORM_WINDOWS
static void fiberContextTrampoline(FiberContextEntry entry, void* userData) { SC_fiberContextEnter(entry, userData); }
#elif SC_PLATFORM_INTEL && SC_PLATFORM_64_BIT
extern "C" void SC_fiberContextTrampoline();
extern "C" void SC_fiberContextSwitch(FiberContextPlatform* from, FiberContextPlatform* to);

__attribute__((naked)) void SC_fiberContextTrampoline()
{
    __asm__ __volatile__("movq %r12, %rdi\n"
                         "movq %r13, %rsi\n"
                         "subq $8, %rsp\n"
                         "call " SC_FIBER_CONTEXT_ENTER_SYMBOL "\n"
                         "ud2\n");
}

__attribute__((naked)) void SC_fiberContextSwitch(FiberContextPlatform*, FiberContextPlatform*)
{
    __asm__ __volatile__("movq %rsp, 0(%rdi)\n"
                         "movq %rbp, 8(%rdi)\n"
                         "movq %rbx, 16(%rdi)\n"
                         "movq %r12, 24(%rdi)\n"
                         "movq %r13, 32(%rdi)\n"
                         "movq %r14, 40(%rdi)\n"
                         "movq %r15, 48(%rdi)\n"
                         "movq 0(%rsi), %rsp\n"
                         "movq 8(%rsi), %rbp\n"
                         "movq 16(%rsi), %rbx\n"
                         "movq 24(%rsi), %r12\n"
                         "movq 32(%rsi), %r13\n"
                         "movq 40(%rsi), %r14\n"
                         "movq 48(%rsi), %r15\n"
                         "retq\n");
}
#elif SC_PLATFORM_ARM64
extern "C" void SC_fiberContextTrampoline();
extern "C" void SC_fiberContextSwitch(FiberContextPlatform* from, FiberContextPlatform* to);

#define SC_FIBER_ARM64_TRAMPOLINE_ASM                                                                                  \
    "mov x0, x19\n"                                                                                                    \
    "mov x1, x20\n"                                                                                                    \
    "bl " SC_FIBER_CONTEXT_ENTER_SYMBOL "\n"                                                                           \
    "brk #0\n"
#define SC_FIBER_ARM64_SWITCH_ASM                                                                                      \
    "mov x2, sp\n"                                                                                                     \
    "str x2, [x0, #0]\n"                                                                                               \
    "stp x19, x20, [x0, #8]\n"                                                                                         \
    "stp x21, x22, [x0, #24]\n"                                                                                        \
    "stp x23, x24, [x0, #40]\n"                                                                                        \
    "stp x25, x26, [x0, #56]\n"                                                                                        \
    "stp x27, x28, [x0, #72]\n"                                                                                        \
    "stp x29, x30, [x0, #88]\n"                                                                                        \
    "stp d8, d9, [x0, #104]\n"                                                                                         \
    "stp d10, d11, [x0, #120]\n"                                                                                       \
    "stp d12, d13, [x0, #136]\n"                                                                                       \
    "stp d14, d15, [x0, #152]\n"                                                                                       \
    "ldr x2, [x1, #0]\n"                                                                                               \
    "mov sp, x2\n"                                                                                                     \
    "ldp x19, x20, [x1, #8]\n"                                                                                         \
    "ldp x21, x22, [x1, #24]\n"                                                                                        \
    "ldp x23, x24, [x1, #40]\n"                                                                                        \
    "ldp x25, x26, [x1, #56]\n"                                                                                        \
    "ldp x27, x28, [x1, #72]\n"                                                                                        \
    "ldp x29, x30, [x1, #88]\n"                                                                                        \
    "ldp d8, d9, [x1, #104]\n"                                                                                         \
    "ldp d10, d11, [x1, #120]\n"                                                                                       \
    "ldp d12, d13, [x1, #136]\n"                                                                                       \
    "ldp d14, d15, [x1, #152]\n"                                                                                       \
    "ret\n"

#if SC_COMPILER_GCC
// GCC does not support naked functions on AArch64; file-level assembly avoids a compiler prologue.
__asm__(".text\n.p2align 2\n.global SC_fiberContextTrampoline\n"
        ".type SC_fiberContextTrampoline, %function\nSC_fiberContextTrampoline:\n" SC_FIBER_ARM64_TRAMPOLINE_ASM
        ".size SC_fiberContextTrampoline, .-SC_fiberContextTrampoline\n"
        ".p2align 2\n.global SC_fiberContextSwitch\n"
        ".type SC_fiberContextSwitch, %function\nSC_fiberContextSwitch:\n" SC_FIBER_ARM64_SWITCH_ASM
        ".size SC_fiberContextSwitch, .-SC_fiberContextSwitch\n");
#else
__attribute__((naked)) void SC_fiberContextTrampoline() { __asm__ __volatile__(SC_FIBER_ARM64_TRAMPOLINE_ASM); }

__attribute__((naked)) void SC_fiberContextSwitch(FiberContextPlatform*, FiberContextPlatform*)
{
    __asm__ __volatile__(SC_FIBER_ARM64_SWITCH_ASM);
}
#endif
#undef SC_FIBER_ARM64_TRAMPOLINE_ASM
#undef SC_FIBER_ARM64_SWITCH_ASM
#endif

static thread_local FiberWorker*    currentFiberWorker    = nullptr;
static thread_local FiberJobWorker* currentFiberJobWorker = nullptr;

static SC_FIBERS_NO_INLINE FiberWorker* currentWorkerFor(FiberScheduler& scheduler)
{
    return currentFiberWorker != nullptr and currentFiberWorker->isActive() and
                   currentFiberWorker->scheduler() == &scheduler
               ? currentFiberWorker
               : nullptr;
}

static SC_FIBERS_NO_INLINE const FiberWorker* currentWorkerFor(const FiberScheduler& scheduler)
{
    return currentFiberWorker != nullptr and currentFiberWorker->isActive() and
                   currentFiberWorker->scheduler() == &scheduler
               ? currentFiberWorker
               : nullptr;
}

static SC_FIBERS_NO_INLINE FiberJobWorker* currentJobWorkerFor(FiberJobScheduler& scheduler)
{
    return currentFiberJobWorker != nullptr and currentFiberJobWorker->isActive() and
                   currentFiberJobWorker->scheduler() == &scheduler
               ? currentFiberJobWorker
               : nullptr;
}

#undef SC_FIBERS_NO_INLINE

static int32_t fiberAtomicLoad(volatile int32_t& value)
{
#if SC_PLATFORM_WINDOWS
    return InterlockedCompareExchange(reinterpret_cast<volatile long*>(&value), 0, 0);
#else
    return __atomic_load_n(&value, __ATOMIC_ACQUIRE);
#endif
}

static void fiberAtomicStore(volatile int32_t& value, int32_t newValue)
{
#if SC_PLATFORM_WINDOWS
    InterlockedExchange(reinterpret_cast<volatile long*>(&value), newValue);
#else
    __atomic_store_n(&value, newValue, __ATOMIC_RELEASE);
#endif
}

static uint32_t fiberAtomicLoadUInt32(const volatile uint32_t& value)
{
#if SC_PLATFORM_WINDOWS
    return static_cast<uint32_t>(
        InterlockedCompareExchange(reinterpret_cast<volatile long*>(const_cast<volatile uint32_t*>(&value)), 0, 0));
#else
    return __atomic_load_n(&value, __ATOMIC_ACQUIRE);
#endif
}

static void fiberAtomicStoreUInt32(volatile uint32_t& value, uint32_t newValue)
{
#if SC_PLATFORM_WINDOWS
    InterlockedExchange(reinterpret_cast<volatile long*>(&value), static_cast<long>(newValue));
#else
    __atomic_store_n(&value, newValue, __ATOMIC_RELEASE);
#endif
}

static uint32_t fiberAtomicFetchAddUInt32(volatile uint32_t& value, uint32_t amount)
{
#if SC_PLATFORM_WINDOWS
    return static_cast<uint32_t>(
        InterlockedExchangeAdd(reinterpret_cast<volatile long*>(&value), static_cast<long>(amount)));
#else
    return __atomic_fetch_add(&value, amount, __ATOMIC_ACQ_REL);
#endif
}

static uint32_t fiberAtomicFetchSubUInt32(volatile uint32_t& value, uint32_t amount)
{
#if SC_PLATFORM_WINDOWS
    return static_cast<uint32_t>(
        InterlockedExchangeAdd(reinterpret_cast<volatile long*>(&value), -static_cast<long>(amount)));
#else
    return __atomic_fetch_sub(&value, amount, __ATOMIC_ACQ_REL);
#endif
}

static size_t fiberAtomicLoadSize(const volatile size_t& value)
{
#if SC_PLATFORM_WINDOWS
#if SC_PLATFORM_64_BIT
    return static_cast<size_t>(InterlockedCompareExchange64(
        reinterpret_cast<volatile long long*>(const_cast<volatile size_t*>(&value)), 0, 0));
#else
    return static_cast<size_t>(
        InterlockedCompareExchange(reinterpret_cast<volatile long*>(const_cast<volatile size_t*>(&value)), 0, 0));
#endif
#else
    return __atomic_load_n(&value, __ATOMIC_ACQUIRE);
#endif
}

static void fiberAtomicStoreSize(volatile size_t& value, size_t newValue)
{
#if SC_PLATFORM_WINDOWS
#if SC_PLATFORM_64_BIT
    InterlockedExchange64(reinterpret_cast<volatile long long*>(&value), static_cast<long long>(newValue));
#else
    InterlockedExchange(reinterpret_cast<volatile long*>(&value), static_cast<long>(newValue));
#endif
#else
    __atomic_store_n(&value, newValue, __ATOMIC_RELEASE);
#endif
}

static size_t fiberAtomicFetchAddSize(volatile size_t& value, size_t amount)
{
#if SC_PLATFORM_WINDOWS
#if SC_PLATFORM_64_BIT
    return static_cast<size_t>(
        InterlockedExchangeAdd64(reinterpret_cast<volatile long long*>(&value), static_cast<long long>(amount)));
#else
    return static_cast<size_t>(
        InterlockedExchangeAdd(reinterpret_cast<volatile long*>(&value), static_cast<long>(amount)));
#endif
#else
    return __atomic_fetch_add(&value, amount, __ATOMIC_ACQ_REL);
#endif
}

static size_t fiberAtomicFetchSubSize(volatile size_t& value, size_t amount)
{
#if SC_PLATFORM_WINDOWS
#if SC_PLATFORM_64_BIT
    return static_cast<size_t>(
        InterlockedExchangeAdd64(reinterpret_cast<volatile long long*>(&value), -static_cast<long long>(amount)));
#else
    return static_cast<size_t>(
        InterlockedExchangeAdd(reinterpret_cast<volatile long*>(&value), -static_cast<long>(amount)));
#endif
#else
    return __atomic_fetch_sub(&value, amount, __ATOMIC_ACQ_REL);
#endif
}

static bool fiberAtomicCompareExchangeSize(volatile size_t& value, size_t& expected, size_t desired)
{
#if SC_PLATFORM_WINDOWS
#if SC_PLATFORM_64_BIT
    const long long original =
        InterlockedCompareExchange64(reinterpret_cast<volatile long long*>(&value), static_cast<long long>(desired),
                                     static_cast<long long>(expected));
#else
    const long original = InterlockedCompareExchange(reinterpret_cast<volatile long*>(&value),
                                                     static_cast<long>(desired), static_cast<long>(expected));
#endif
    const size_t observed = static_cast<size_t>(original);
    if (observed == expected)
    {
        return true;
    }
    expected = observed;
    return false;
#else
    return __atomic_compare_exchange_n(&value, &expected, desired, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
#endif
}

static void fiberJobActivationLock(volatile int32_t& lockValue);

static void fiberJobAddCount(volatile size_t& count, volatile int32_t& activationLock, size_t amount)
{
    if (amount == 0)
    {
        return;
    }
    size_t observed = fiberAtomicLoadSize(count);
    while (observed != 0)
    {
        if (fiberAtomicCompareExchangeSize(count, observed, observed + amount))
        {
            return;
        }
    }
    // A positive-only CAS cannot reactivate a zero domain while a confirming observer holds its gate.
    fiberJobActivationLock(activationLock);
    fiberAtomicFetchAddSize(count, amount);
    fiberSchedulerUnlock(activationLock);
}

static void fiberAtomicSequentialFence()
{
#if SC_PLATFORM_WINDOWS
    MemoryBarrier();
#else
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
#endif
}

static void fiberCpuRelax()
{
#if SC_PLATFORM_WINDOWS
    YieldProcessor();
#elif SC_PLATFORM_ARM64
    __asm__ volatile("yield" ::: "memory");
#else
    __asm__ volatile("pause" ::: "memory");
#endif
}

static void fiberJobActivationLock(volatile int32_t& lockValue)
{
#if SC_PLATFORM_WINDOWS
    while (InterlockedCompareExchange(reinterpret_cast<volatile long*>(&lockValue), 1, 0) != 0)
    {
        fiberCpuRelax();
    }
#else
    int32_t expected = 0;
    while (not __atomic_compare_exchange_n(&lockValue, &expected, 1, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
    {
        // Poll a held gate without repeatedly requesting exclusive ownership of its cache line.
        while (__atomic_load_n(&lockValue, __ATOMIC_RELAXED) != 0)
        {
            fiberCpuRelax();
        }
        expected = 0;
    }
#endif
}

} // namespace

struct FiberWorkerPoolWakeEvent
{
#if SC_PLATFORM_WINDOWS
    mutable CRITICAL_SECTION mutex;
    CONDITION_VARIABLE       condition;
    volatile uint32_t        generation     = 0;
    volatile uint32_t        parked         = 0;
    uint32_t                 pendingSignals = 0;
    uint32_t                 wakeSignals    = 0;

    FiberWorkerPoolWakeEvent()
    {
        ::InitializeCriticalSection(&mutex);
        ::InitializeConditionVariable(&condition);
    }

    ~FiberWorkerPoolWakeEvent() { ::DeleteCriticalSection(&mutex); }

    void notifyOne()
    {
        fiberAtomicFetchAddUInt32(generation, 1);
        if (fiberAtomicLoadUInt32(parked) == 0)
        {
            return;
        }
        ::EnterCriticalSection(&mutex);
        if (pendingSignals < fiberAtomicLoadUInt32(parked))
        {
            pendingSignals += 1;
            wakeSignals += 1;
            ::WakeConditionVariable(&condition);
        }
        ::LeaveCriticalSection(&mutex);
    }

    void notifyAll()
    {
        fiberAtomicFetchAddUInt32(generation, 1);
        if (fiberAtomicLoadUInt32(parked) == 0)
        {
            return;
        }
        ::EnterCriticalSection(&mutex);
        pendingSignals = fiberAtomicLoadUInt32(parked);
        ::WakeAllConditionVariable(&condition);
        ::LeaveCriticalSection(&mutex);
    }

    [[nodiscard]] bool wait(uint32_t observedGeneration)
    {
        ::EnterCriticalSection(&mutex);
        bool conditionWaited = false;
        while (fiberAtomicLoadUInt32(generation) == observedGeneration)
        {
            // Publish park intent before the final generation check. A racing notifier either changes the generation
            // first or observes this worker and signals after the condition wait atomically releases the mutex.
            fiberAtomicFetchAddUInt32(parked, 1);
            if (fiberAtomicLoadUInt32(generation) == observedGeneration)
            {
                conditionWaited = true;
                ::SleepConditionVariableCS(&condition, &mutex, INFINITE);
                // A same-generation wake still consumes its OS notification before re-parking.
                if (pendingSignals > 0)
                {
                    pendingSignals -= 1;
                }
            }
            fiberAtomicFetchSubUInt32(parked, 1);
        }
        ::LeaveCriticalSection(&mutex);
        return conditionWaited;
    }

#else
    mutable pthread_mutex_t mutex;
    pthread_cond_t          condition;
    volatile uint32_t       generation     = 0;
    volatile uint32_t       parked         = 0;
    uint32_t                pendingSignals = 0;
    uint32_t                wakeSignals    = 0;

    FiberWorkerPoolWakeEvent()
    {
        ::pthread_mutex_init(&mutex, nullptr);
        ::pthread_cond_init(&condition, nullptr);
    }

    ~FiberWorkerPoolWakeEvent()
    {
        ::pthread_cond_destroy(&condition);
        ::pthread_mutex_destroy(&mutex);
    }

    void notifyOne()
    {
        fiberAtomicFetchAddUInt32(generation, 1);
        if (fiberAtomicLoadUInt32(parked) == 0)
        {
            return;
        }
        ::pthread_mutex_lock(&mutex);
        if (pendingSignals < fiberAtomicLoadUInt32(parked))
        {
            pendingSignals += 1;
            wakeSignals += 1;
            ::pthread_cond_signal(&condition);
        }
        ::pthread_mutex_unlock(&mutex);
    }

    void notifyAll()
    {
        fiberAtomicFetchAddUInt32(generation, 1);
        if (fiberAtomicLoadUInt32(parked) == 0)
        {
            return;
        }
        ::pthread_mutex_lock(&mutex);
        pendingSignals = fiberAtomicLoadUInt32(parked);
        ::pthread_cond_broadcast(&condition);
        ::pthread_mutex_unlock(&mutex);
    }

    [[nodiscard]] bool wait(uint32_t observedGeneration)
    {
        ::pthread_mutex_lock(&mutex);
        bool conditionWaited = false;
        while (fiberAtomicLoadUInt32(generation) == observedGeneration)
        {
            // Publish park intent before the final generation check. A racing notifier either changes the generation
            // first or observes this worker and signals after the condition wait atomically releases the mutex.
            fiberAtomicFetchAddUInt32(parked, 1);
            if (fiberAtomicLoadUInt32(generation) == observedGeneration)
            {
                conditionWaited = true;
                const int res   = ::pthread_cond_wait(&condition, &mutex);
                (void)res;
                // A same-generation wake still consumes its OS notification before re-parking.
                if (pendingSignals > 0)
                {
                    pendingSignals -= 1;
                }
            }
            fiberAtomicFetchSubUInt32(parked, 1);
        }
        ::pthread_mutex_unlock(&mutex);
        return conditionWaited;
    }

#endif

    void notifyWithoutSignal() { fiberAtomicFetchAddUInt32(generation, 1); }

    uint32_t currentGeneration() const { return fiberAtomicLoadUInt32(generation); }

    [[nodiscard]] uint32_t parkedCount() const { return fiberAtomicLoadUInt32(parked); }

    void getDiagnostics(FiberWorkerPoolWakeDiagnostics& outDiagnostics) const
    {
#if SC_PLATFORM_WINDOWS
        ::EnterCriticalSection(&mutex);
#else
        ::pthread_mutex_lock(&mutex);
#endif
        outDiagnostics.wakeNotifications = fiberAtomicLoadUInt32(generation);
        outDiagnostics.wakeSignals       = wakeSignals;
#if SC_PLATFORM_WINDOWS
        ::LeaveCriticalSection(&mutex);
#else
        ::pthread_mutex_unlock(&mutex);
#endif
    }

    void resetDiagnostics()
    {
#if SC_PLATFORM_WINDOWS
        ::EnterCriticalSection(&mutex);
#else
        ::pthread_mutex_lock(&mutex);
#endif
        SC_FIBERS_ASSERT_RELEASE(fiberAtomicLoadUInt32(parked) == 0 and pendingSignals == 0);
        fiberAtomicStoreUInt32(generation, 0);
        pendingSignals = 0;
        wakeSignals    = 0;
#if SC_PLATFORM_WINDOWS
        ::LeaveCriticalSection(&mutex);
#else
        ::pthread_mutex_unlock(&mutex);
#endif
    }
};

static_assert(sizeof(FiberWorkerPoolWakeEvent) <= FiberWorkerPool::WakeEventDefinition::Default,
              "Increase FiberWorkerPool::WakeEventDefinition opaque storage size");

template <>
void FiberWorkerPool::WakeEventOpaque::construct(Handle& buffer)
{
    placementNew(buffer.reinterpret_as<Object>());
}

template <>
void FiberWorkerPool::WakeEventOpaque::destruct(Object& obj)
{
    obj.~Object();
}

static_assert(sizeof(FiberWorkerPoolWakeEvent) <= FiberJobWorkerPool::WakeEventDefinition::Default,
              "Increase FiberJobWorkerPool::WakeEventDefinition opaque storage size");

template <>
void FiberJobWorkerPool::WakeEventOpaque::construct(Handle& buffer)
{
    placementNew(buffer.reinterpret_as<Object>());
}

template <>
void FiberJobWorkerPool::WakeEventOpaque::destruct(Object& obj)
{
    obj.~Object();
}

struct FiberScheduler::LockGuard
{
    explicit LockGuard(const FiberScheduler& fiberScheduler, LockCategory category = LockCategory::Control)
        : scheduler(fiberScheduler)
    {
        scheduler.lock(category);
    }
    ~LockGuard() { scheduler.unlock(); }

    LockGuard(const LockGuard&)            = delete;
    LockGuard& operator=(const LockGuard&) = delete;

    const FiberScheduler& scheduler;
};

struct FiberScheduler::InjectionLockGuard
{
    explicit InjectionLockGuard(const FiberScheduler& fiberScheduler) : scheduler(fiberScheduler)
    {
        scheduler.lockInjection();
    }
    ~InjectionLockGuard() { scheduler.unlockInjection(); }

    InjectionLockGuard(const InjectionLockGuard&)            = delete;
    InjectionLockGuard& operator=(const InjectionLockGuard&) = delete;

    const FiberScheduler& scheduler;
};

struct FiberScheduler::InjectionSlot
{
    FiberTask*      task     = nullptr;
    volatile size_t sequence = 0;
};

FiberWorker::FiberWorker() = default;

FiberWorker::~FiberWorker()
{
    SC_FIBERS_ASSERT_RELEASE(not workerActive);
    SC_FIBERS_ASSERT_RELEASE(localReadyHead == nullptr);
    SC_FIBERS_ASSERT_RELEASE(localReadyTail == nullptr);
    SC_FIBERS_ASSERT_RELEASE(activeHead == nullptr);
    SC_FIBERS_ASSERT_RELEASE(localDeque == nullptr);
    SC_FIBERS_ASSERT_RELEASE(localDequeAllocator == nullptr);
    SC_FIBERS_ASSERT_RELEASE(localReadyFibers == 0);
    SC_FIBERS_ASSERT_RELEASE(localDequeCapacity == 0);
    SC_FIBERS_ASSERT_RELEASE(localDequeHead == 0);
    SC_FIBERS_ASSERT_RELEASE(fiberAtomicLoadSize(localDequeTop) == 0);
    SC_FIBERS_ASSERT_RELEASE(fiberAtomicLoadSize(localDequeBottom) == 0);
}

bool FiberWorker::isActive() const { return workerActive; }

FiberScheduler* FiberWorker::scheduler() { return workerScheduler; }

const FiberScheduler* FiberWorker::scheduler() const { return workerScheduler; }

FiberTask* FiberWorker::runningTask() { return workerTask; }

const FiberTask* FiberWorker::runningTask() const { return workerTask; }

Result FiberWorker::begin(FiberScheduler& fiberScheduler)
{
    SC_FIBERS_ASSERT_RELEASE(not workerActive);
    workerScheduler = &fiberScheduler;
    if (localSchedulingActive)
    {
        localQueueScheduler = &fiberScheduler;
    }
    workerTask   = nullptr;
    workerActive = true;
    return FiberContextOperations::captureCurrent(rootContext());
}

void FiberWorker::end()
{
    workerActive    = false;
    workerScheduler = nullptr;
    workerTask      = nullptr;
    if (not localSchedulingActive)
    {
        SC_FIBERS_ASSERT_RELEASE(localReadyHead == nullptr);
        SC_FIBERS_ASSERT_RELEASE(localReadyTail == nullptr);
        SC_FIBERS_ASSERT_RELEASE(localReadyFibers == 0);
        localDequeHead = 0;
        fiberAtomicStoreSize(localDequeTop, 0);
        fiberAtomicStoreSize(localDequeBottom, 0);
        localQueueScheduler = nullptr;
    }
}

FiberContext& FiberWorker::rootContext() { return rootContextStorage.reinterpret_as<FiberContext>(); }

struct FiberWorkerPoolThreadEntry
{
#if SC_PLATFORM_WINDOWS
    static DWORD WINAPI run(void* argument)
#else
    static void* run(void* argument)
#endif
    {
        FiberWorkerThread& thread = *static_cast<FiberWorkerThread*>(argument);
        thread.threadResult       = thread.runThreadEntry();
#if SC_PLATFORM_WINDOWS
        return 0;
#else
        return nullptr;
#endif
    }
};

FiberWorkerThread::FiberWorkerThread() = default;

FiberWorkerThread::~FiberWorkerThread() { SC_FIBERS_ASSERT_RELEASE(not started); }

bool FiberWorkerThread::wasStarted() const { return started; }

Result FiberWorkerThread::result() const { return threadResult; }

Result FiberWorkerThread::applyThreadPolicy()
{
    const FiberWorkerThreadPriority threadPriority = static_cast<FiberWorkerThreadPriority>(priority);
#if SC_PLATFORM_WINDOWS
    if (threadPriority != FiberWorkerThreadPriority::Default)
    {
        int nativePriority = THREAD_PRIORITY_NORMAL;
        switch (threadPriority)
        {
        case FiberWorkerThreadPriority::Default:
        case FiberWorkerThreadPriority::Normal: nativePriority = THREAD_PRIORITY_NORMAL; break;
        case FiberWorkerThreadPriority::Low: nativePriority = THREAD_PRIORITY_BELOW_NORMAL; break;
        case FiberWorkerThreadPriority::High: nativePriority = THREAD_PRIORITY_ABOVE_NORMAL; break;
        }
        if (::SetThreadPriority(::GetCurrentThread(), nativePriority) == 0)
            return Result::Error(FibersResultCategory, FibersError::ThreadPriorityApplyFailed);
    }
    if (affinityMask != 0)
    {
        if (::SetThreadAffinityMask(::GetCurrentThread(), static_cast<DWORD_PTR>(affinityMask)) == 0)
            return Result::Error(FibersResultCategory, FibersError::ThreadAffinityApplyFailed);
    }
#elif SC_PLATFORM_LINUX
    if (threadPriority != FiberWorkerThreadPriority::Default and threadPriority != FiberWorkerThreadPriority::Normal)
    {
        return Result::Error(FibersResultCategory, FibersError::OperationUnsupported);
    }
    if (affinityMask != 0)
    {
        cpu_set_t cpuSet;
        CPU_ZERO(&cpuSet);
        for (size_t bit = 0; bit < 64; ++bit)
        {
            if ((affinityMask & (uint64_t(1) << bit)) != 0)
            {
                CPU_SET(bit, &cpuSet);
            }
        }
        if (::pthread_setaffinity_np(::pthread_self(), sizeof(cpuSet), &cpuSet) != 0)
            return Result::Error(FibersResultCategory, FibersError::ThreadAffinityApplyFailed);
    }
#else
    if (threadPriority != FiberWorkerThreadPriority::Default and threadPriority != FiberWorkerThreadPriority::Normal)
    {
        return Result::Error(FibersResultCategory, FibersError::OperationUnsupported);
    }
    if (affinityMask != 0)
    {
        return Result::Error(FibersResultCategory, FibersError::OperationUnsupported);
    }
#endif
    return Result(true);
}

Result FiberWorkerThread::startThread()
{
    SC_FIBERS_ASSERT_RELEASE(not started);
    threadResult = Result(true);
#if SC_PLATFORM_WINDOWS
    DWORD   threadID     = 0;
    HANDLE& threadHandle = threadStorage.reinterpret_as<HANDLE>();
    threadHandle = ::CreateThread(0, 512 * 1024, FiberWorkerPoolThreadEntry::run, this, CREATE_SUSPENDED, &threadID);
    if (threadHandle == nullptr)
    {
        return Result::Error(FibersResultCategory, FibersError::ThreadStartFailed);
    }
    started = true;
    ::ResumeThread(threadHandle);
#else
    pthread_t& threadHandle = threadStorage.reinterpret_as<pthread_t>();
    static_assert(sizeof(pthread_t) <= FiberWorkerThreadStorageSize, "Increase FiberWorkerThreadStorageSize");
    const int res = ::pthread_create(&threadHandle, nullptr, FiberWorkerPoolThreadEntry::run, this);
    if (res != 0)
    {
        return Result::Error(FibersResultCategory, FibersError::ThreadStartFailed);
    }
    started = true;
#endif
    return Result(true);
}

Result FiberWorkerThread::joinThread()
{
    if (not started)
    {
        return Result(true);
    }
#if SC_PLATFORM_WINDOWS
    HANDLE& threadHandle = threadStorage.reinterpret_as<HANDLE>();
    ::WaitForSingleObject(threadHandle, INFINITE);
    ::CloseHandle(threadHandle);
    threadHandle = nullptr;
#else
    pthread_t& threadHandle = threadStorage.reinterpret_as<pthread_t>();
    const int  res          = ::pthread_join(threadHandle, nullptr);
    if (res != 0)
    {
        return Result::Error(FibersResultCategory, FibersError::ThreadJoinFailed);
    }
#endif
    started = false;
    return threadResult;
}

Result FiberWorkerThread::runThreadEntry()
{
    if (pool == nullptr)
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidState);
    }
    SC_TRY(applyThreadPolicy());
    if (stackGrowthRuntime == nullptr)
    {
        return pool->workerMain(workerIndex);
    }

    SC_TRY(stackGrowthThread.create(*stackGrowthRuntime, stackGrowthSignalStackStorage));
    Result workerResult = pool->workerMain(workerIndex);
    Result closeResult  = stackGrowthThread.close();
    return workerResult ? closeResult : workerResult;
}

struct FiberJobWorkerPoolThreadEntry
{
#if SC_PLATFORM_WINDOWS
    static DWORD WINAPI run(void* argument)
#else
    static void* run(void* argument)
#endif
    {
        FiberJobWorkerThread& thread = *static_cast<FiberJobWorkerThread*>(argument);
        thread.threadResult          = thread.runThreadEntry();
#if SC_PLATFORM_WINDOWS
        return 0;
#else
        return nullptr;
#endif
    }
};

FiberJobWorkerThread::FiberJobWorkerThread() = default;

FiberJobWorkerThread::~FiberJobWorkerThread() { SC_FIBERS_ASSERT_RELEASE(not started); }

bool FiberJobWorkerThread::wasStarted() const { return started; }

Result FiberJobWorkerThread::result() const { return threadResult; }

Result FiberJobWorkerThread::applyThreadPolicy()
{
    const FiberWorkerThreadPriority threadPriority = static_cast<FiberWorkerThreadPriority>(priority);
#if SC_PLATFORM_WINDOWS
    if (threadPriority != FiberWorkerThreadPriority::Default)
    {
        int nativePriority = THREAD_PRIORITY_NORMAL;
        switch (threadPriority)
        {
        case FiberWorkerThreadPriority::Default:
        case FiberWorkerThreadPriority::Normal: nativePriority = THREAD_PRIORITY_NORMAL; break;
        case FiberWorkerThreadPriority::Low: nativePriority = THREAD_PRIORITY_BELOW_NORMAL; break;
        case FiberWorkerThreadPriority::High: nativePriority = THREAD_PRIORITY_ABOVE_NORMAL; break;
        }
        if (::SetThreadPriority(::GetCurrentThread(), nativePriority) == 0)
            return Result::Error(FibersResultCategory, FibersError::ThreadPriorityApplyFailed);
    }
    if (affinityMask != 0)
    {
        if (::SetThreadAffinityMask(::GetCurrentThread(), static_cast<DWORD_PTR>(affinityMask)) == 0)
            return Result::Error(FibersResultCategory, FibersError::ThreadAffinityApplyFailed);
    }
#elif SC_PLATFORM_LINUX
    if (threadPriority != FiberWorkerThreadPriority::Default and threadPriority != FiberWorkerThreadPriority::Normal)
    {
        return Result::Error(FibersResultCategory, FibersError::OperationUnsupported);
    }
    if (affinityMask != 0)
    {
        cpu_set_t cpuSet;
        CPU_ZERO(&cpuSet);
        for (size_t bit = 0; bit < 64; ++bit)
        {
            if ((affinityMask & (uint64_t(1) << bit)) != 0)
            {
                CPU_SET(bit, &cpuSet);
            }
        }
        if (::pthread_setaffinity_np(::pthread_self(), sizeof(cpuSet), &cpuSet) != 0)
            return Result::Error(FibersResultCategory, FibersError::ThreadAffinityApplyFailed);
    }
#else
    if (threadPriority != FiberWorkerThreadPriority::Default and threadPriority != FiberWorkerThreadPriority::Normal)
    {
        return Result::Error(FibersResultCategory, FibersError::OperationUnsupported);
    }
    if (affinityMask != 0)
    {
        return Result::Error(FibersResultCategory, FibersError::OperationUnsupported);
    }
#endif
    return Result(true);
}

Result FiberJobWorkerThread::startThread()
{
    SC_FIBERS_ASSERT_RELEASE(not started);
    threadResult = Result(true);
#if SC_PLATFORM_WINDOWS
    DWORD   threadID     = 0;
    HANDLE& threadHandle = threadStorage.reinterpret_as<HANDLE>();
    threadHandle = ::CreateThread(0, 512 * 1024, FiberJobWorkerPoolThreadEntry::run, this, CREATE_SUSPENDED, &threadID);
    if (threadHandle == nullptr)
    {
        return Result::Error(FibersResultCategory, FibersError::ThreadStartFailed);
    }
    started = true;
    ::ResumeThread(threadHandle);
#else
    pthread_t& threadHandle = threadStorage.reinterpret_as<pthread_t>();
    static_assert(sizeof(pthread_t) <= FiberWorkerThreadStorageSize, "Increase FiberWorkerThreadStorageSize");
    const int result = ::pthread_create(&threadHandle, nullptr, FiberJobWorkerPoolThreadEntry::run, this);
    if (result != 0)
    {
        return Result::Error(FibersResultCategory, FibersError::ThreadStartFailed);
    }
    started = true;
#endif
    return Result(true);
}

Result FiberJobWorkerThread::joinThread()
{
    if (not started)
    {
        return Result(true);
    }
#if SC_PLATFORM_WINDOWS
    HANDLE& threadHandle = threadStorage.reinterpret_as<HANDLE>();
    ::WaitForSingleObject(threadHandle, INFINITE);
    ::CloseHandle(threadHandle);
    threadHandle = nullptr;
#else
    pthread_t& threadHandle = threadStorage.reinterpret_as<pthread_t>();
    const int  result       = ::pthread_join(threadHandle, nullptr);
    if (result != 0)
    {
        return Result::Error(FibersResultCategory, FibersError::ThreadJoinFailed);
    }
#endif
    started = false;
    return threadResult;
}

Result FiberJobWorkerThread::runThreadEntry()
{
    if (pool == nullptr)
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidState);
    }
    SC_TRY(applyThreadPolicy());
    return pool->workerMain(workerIndex);
}

FiberWorkerPool::FiberWorkerPool() = default;

FiberWorkerPool::~FiberWorkerPool() { SC_FIBERS_ASSERT_RELEASE(not isRunning()); }

Result FiberWorkerPool::start(FiberScheduler& scheduler, Span<FiberWorker> workerStorage,
                              Span<FiberWorkerThread> threadStorage)
{
    FiberWorkerPoolOptions options;
    return start(scheduler, workerStorage, threadStorage, options);
}

Result FiberWorkerPool::start(FiberScheduler& scheduler, Span<FiberWorker> workerStorage,
                              Span<FiberWorkerThread> threadStorage, const FiberWorkerPoolOptions& options)
{
    if (scheduler.usesRuntimeOwnedStacks())
    {
        return Result::Error(FibersResultCategory, FibersError::OperationUnsupported);
    }
    if (isRunning())
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidState);
    }
    if (workerStorage.empty() or threadStorage.empty())
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidConfiguration);
    }
    if (workerStorage.sizeInElements() != threadStorage.sizeInElements())
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidConfiguration);
    }
    if ((options.dequeAllocator == nullptr) != (options.dequeCapacityPerWorker == 0))
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidConfiguration);
    }
    if ((options.injectionAllocator == nullptr) != (options.injectionCapacity == 0))
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidConfiguration);
    }
    if (not options.affinityMasks.empty() and options.affinityMasks.sizeInElements() != workerStorage.sizeInElements())
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidConfiguration);
    }
    if (options.stackGrowthRuntime == nullptr and not options.stackGrowthSignalStackStorage.empty())
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidConfiguration);
    }
    if (options.stackGrowthRuntime != nullptr)
    {
        if (not options.stackGrowthRuntime->isOpen())
        {
            return Result::Error(FibersResultCategory, FibersError::InvalidState);
        }
#if !SC_PLATFORM_WINDOWS
        const size_t signalStackCount =
            options.stackGrowthSignalStackStorage.sizeInBytes() / FiberStackGrowthSignalStackSize;
        if (signalStackCount < workerStorage.sizeInElements())
        {
            return Result::Error(FibersResultCategory, FibersError::StorageTooSmall);
        }
#endif
    }
#if SC_PLATFORM_APPLE
    if (not options.affinityMasks.empty())
    {
        return Result::Error(FibersResultCategory, FibersError::OperationUnsupported);
    }
#endif
#if not SC_PLATFORM_WINDOWS
    if (options.threadPriority != FiberWorkerThreadPriority::Default and
        options.threadPriority != FiberWorkerThreadPriority::Normal)
    {
        return Result::Error(FibersResultCategory, FibersError::OperationUnsupported);
    }
#endif

    resetWakeDiagnostics();

    bool createdDeques = false;
    if (options.dequeAllocator != nullptr)
    {
        SC_TRY(scheduler.createWorkerDeques(*options.dequeAllocator, workerStorage, options.dequeCapacityPerWorker));
        createdDeques = true;
    }

    bool createdInjection = false;
    if (options.injectionAllocator != nullptr)
    {
        Result injectionResult = scheduler.createInjectionQueue(*options.injectionAllocator, options.injectionCapacity);
        if (not injectionResult)
        {
            if (createdDeques)
            {
                scheduler.releaseWorkerDeques(workerStorage);
            }
            return injectionResult;
        }
        createdInjection = true;
    }

    poolScheduler      = &scheduler;
    workers            = workerStorage;
    threads            = threadStorage;
    idleSpinAttempts   = options.idleSpinAttempts;
    localDequesCreated = createdDeques;
    injectionCreated   = createdInjection;
    fiberAtomicStore(stopRequested, 0);
    fiberAtomicStore(running, 1);
    {
        FiberScheduler::LockGuard guard(scheduler);
        if (scheduler.workerPool != nullptr)
        {
            if (injectionCreated)
            {
                scheduler.releaseInjectionQueue();
                injectionCreated = false;
            }
            if (localDequesCreated)
            {
                scheduler.releaseWorkerDeques(workers);
                localDequesCreated = false;
            }
            poolScheduler    = nullptr;
            workers          = {};
            threads          = {};
            idleSpinAttempts = 0;
            fiberAtomicStore(running, 0);
            return Result::Error(FibersResultCategory, FibersError::InvalidState);
        }
        scheduler.workerPool = this;
    }

#if not SC_PLATFORM_WINDOWS
    Span<char> stackGrowthSignalStackStorage = options.stackGrowthSignalStackStorage;
#endif
    for (size_t idx = 0; idx < threads.sizeInElements(); ++idx)
    {
        FiberWorker& worker = workers[idx];
        SC_FIBERS_ASSERT_RELEASE(not worker.workerActive);
        SC_FIBERS_ASSERT_RELEASE(worker.localReadyHead == nullptr);
        SC_FIBERS_ASSERT_RELEASE(worker.localReadyTail == nullptr);
        SC_FIBERS_ASSERT_RELEASE(worker.localReadyFibers == 0);
        SC_FIBERS_ASSERT_RELEASE(worker.activeHead == nullptr);
        worker.localDequeHead         = 0;
        worker.localSchedulingActive  = true;
        worker.localQueueScheduler    = &scheduler;
        worker.stealCursor            = (idx + 1) % workers.sizeInElements();
        worker.stealCursorInitialized = true;

        FiberWorkerThread& thread = threads[idx];
        SC_FIBERS_ASSERT_RELEASE(not thread.started);
        thread.pool               = this;
        thread.workerIndex        = idx;
        thread.affinityMask       = options.affinityMasks.empty() ? 0 : options.affinityMasks[idx];
        thread.priority           = static_cast<uint8_t>(options.threadPriority);
        thread.stackGrowthRuntime = options.stackGrowthRuntime;
#if SC_PLATFORM_WINDOWS
        thread.stackGrowthSignalStackStorage = {};
#else
        thread.stackGrowthSignalStackStorage =
            options.stackGrowthRuntime == nullptr
                ? Span<char>{}
                : Span<char>{stackGrowthSignalStackStorage.data() + idx * FiberStackGrowthSignalStackSize,
                             FiberStackGrowthSignalStackSize};
#endif
    }

    {
        FiberScheduler::LockGuard guard(scheduler);
        for (FiberWorker& worker : workers)
        {
            scheduler.adoptWorkerReadyUnlocked(worker);
        }
    }

    for (FiberWorkerThread& thread : threads)
    {
        Result result = thread.startThread();
        if (not result)
        {
            SC_FIBERS_TRUST_RESULT(requestStop());
            SC_FIBERS_TRUST_RESULT(join());
            return result;
        }
    }
    return Result(true);
}

Result FiberWorkerPool::requestStop()
{
    fiberAtomicStore(stopRequested, 1);
    wakeAllWorkers();
    return Result(true);
}

Result FiberWorkerPool::join()
{
    Result firstError = Result(true);
    bool   hasError   = false;
    for (FiberWorkerThread& thread : threads)
    {
        Result result = thread.joinThread();
        if (not result and not hasError)
        {
            firstError = result;
            hasError   = true;
        }
        thread.pool                          = nullptr;
        thread.workerIndex                   = 0;
        thread.affinityMask                  = 0;
        thread.priority                      = 0;
        thread.stackGrowthRuntime            = nullptr;
        thread.stackGrowthSignalStackStorage = {};
    }

    for (FiberWorker& worker : workers)
    {
        SC_FIBERS_ASSERT_RELEASE(worker.localReadyHead == nullptr);
        SC_FIBERS_ASSERT_RELEASE(worker.localReadyTail == nullptr);
        SC_FIBERS_ASSERT_RELEASE(worker.localReadyFibers == 0);
        SC_FIBERS_ASSERT_RELEASE(worker.activeHead == nullptr);
        worker.localDequeHead        = 0;
        worker.localSchedulingActive = false;
        worker.localQueueScheduler   = nullptr;
    }

    if (localDequesCreated and poolScheduler != nullptr)
    {
        poolScheduler->releaseWorkerDeques(workers);
        localDequesCreated = false;
    }
    if (injectionCreated and poolScheduler != nullptr)
    {
        poolScheduler->releaseInjectionQueue();
        injectionCreated = false;
    }

    if (poolScheduler != nullptr)
    {
        FiberScheduler::LockGuard guard(*poolScheduler);
        if (poolScheduler->workerPool == this)
        {
            poolScheduler->workerPool = nullptr;
        }
    }

    workers          = {};
    threads          = {};
    poolScheduler    = nullptr;
    idleSpinAttempts = 0;
    fiberAtomicStore(stopRequested, 0);
    fiberAtomicStore(running, 0);
    return hasError ? firstError : Result(true);
}

Result FiberWorkerPool::shutdown()
{
    SC_TRY(requestStop());
    return join();
}

bool FiberWorkerPool::isRunning() const { return fiberAtomicLoad(running) != 0; }

size_t FiberWorkerPool::workerCount() const { return workers.sizeInElements(); }

size_t FiberWorkerPool::parkedWorkerCount() const { return wakeEvent.get().parkedCount(); }

void FiberWorkerPool::wakeDiagnostics(FiberWorkerPoolWakeDiagnostics& outDiagnostics) const
{
    wakeEvent.get().getDiagnostics(outDiagnostics);
}

void FiberWorkerPool::wakeOneWorker() { wakeEvent.get().notifyOne(); }

void FiberWorkerPool::wakeAllWorkers() { wakeEvent.get().notifyAll(); }

void FiberWorkerPool::resetWakeDiagnostics() { wakeEvent.get().resetDiagnostics(); }

bool FiberWorkerPool::waitForWork(uint32_t observedGeneration) { return wakeEvent.get().wait(observedGeneration); }

uint32_t FiberWorkerPool::wakeGeneration() const { return wakeEvent.get().currentGeneration(); }

Result FiberWorkerPool::workerMain(size_t workerIndex)
{
    if (poolScheduler == nullptr or workerIndex >= workers.sizeInElements())
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidConfiguration);
    }

    FiberScheduler& scheduler            = *poolScheduler;
    FiberWorker&    worker               = workers[workerIndex];
    bool            cancelRequested      = false;
    size_t          consecutiveIdleSpins = 0;
    while (true)
    {
        if (fiberAtomicLoad(stopRequested) != 0 and not cancelRequested)
        {
            SC_TRY(scheduler.requestCancelAll());
            cancelRequested = true;
        }

        if (fiberAtomicLoadSize(scheduler.readyFibers) != 0)
        {
            consecutiveIdleSpins = 0;
            SC_TRY(scheduler.runNoWait(worker, workers));
        }
        else if (consecutiveIdleSpins < idleSpinAttempts)
        {
            consecutiveIdleSpins += 1;
            fiberAtomicFetchAddSize(worker.idleSpinIterations, 1);
            fiberCpuRelax();
        }
        else
        {
            consecutiveIdleSpins              = 0;
            const uint32_t observedGeneration = wakeGeneration();
            if (fiberAtomicLoad(stopRequested) == 0 and
                (scheduler.hasActiveFibers() or fiberAtomicLoadSize(scheduler.injectionPublishing) != 0) and
                fiberAtomicLoadSize(scheduler.readyFibers) == 0)
            {
                fiberAtomicFetchAddSize(worker.parkAttempts, 1);
                if (waitForWork(observedGeneration))
                {
                    fiberAtomicFetchAddSize(worker.parkedWakeups, 1);
                }
            }
            else if (not scheduler.hasActiveFibers() and fiberAtomicLoadSize(scheduler.injectionPublishing) == 0)
            {
                break;
            }
        }
    }
    return Result(true);
}

FiberJobWorkerPool::FiberJobWorkerPool() = default;

FiberJobWorkerPool::~FiberJobWorkerPool() { SC_FIBERS_ASSERT_RELEASE(not isRunning()); }

Result FiberJobWorkerPool::start(FiberJobScheduler& scheduler, Span<FiberJobWorker> workerStorage,
                                 Span<FiberJobWorkerThread> threadStorage, const FiberJobWorkerPoolOptions& options)
{
    if (isRunning())
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidState);
    }
    if (not scheduler.isOpen())
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidState);
    }
    if (workerStorage.empty() or threadStorage.empty())
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidConfiguration);
    }
    if (workerStorage.sizeInElements() != threadStorage.sizeInElements())
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidConfiguration);
    }
    if (options.dequeAllocator == nullptr or options.dequeCapacityPerWorker == 0)
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidConfiguration);
    }
    if (not options.affinityMasks.empty() and options.affinityMasks.sizeInElements() != workerStorage.sizeInElements())
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidConfiguration);
    }
#if SC_PLATFORM_APPLE
    if (not options.affinityMasks.empty())
    {
        return Result::Error(FibersResultCategory, FibersError::OperationUnsupported);
    }
#endif
#if not SC_PLATFORM_WINDOWS
    if (options.threadPriority != FiberWorkerThreadPriority::Default and
        options.threadPriority != FiberWorkerThreadPriority::Normal)
    {
        return Result::Error(FibersResultCategory, FibersError::OperationUnsupported);
    }
#endif

    SC_TRY(scheduler.createWorkerDeques(*options.dequeAllocator, workerStorage, options.dequeCapacityPerWorker));
    fiberSchedulerLock(scheduler.queueLock);
    if (scheduler.workerPool != nullptr)
    {
        fiberSchedulerUnlock(scheduler.queueLock);
        scheduler.releaseWorkerDeques(workerStorage);
        return Result::Error(FibersResultCategory, FibersError::InvalidState);
    }
    scheduler.workerPool = this;
    fiberSchedulerUnlock(scheduler.queueLock);

    poolScheduler     = &scheduler;
    workers           = workerStorage;
    threads           = threadStorage;
    idleSpinAttempts  = options.idleSpinAttempts;
    keepAliveWhenIdle = options.keepAliveWhenIdle;
    for (FiberJobWorker& worker : workers)
    {
        worker.distributedCounts = workers.sizeInElements() > 1;
    }
    wakeEvent.get().resetDiagnostics();
    fiberAtomicStore(stopRequested, 0);
    fiberAtomicStore(running, 1);
    fiberAtomicStoreUInt32(preparingToWait, 0);

    for (size_t index = 0; index < threads.sizeInElements(); ++index)
    {
        FiberJobWorkerThread& thread = threads[index];
        SC_FIBERS_ASSERT_RELEASE(not thread.started);
        thread.pool         = this;
        thread.workerIndex  = index;
        thread.affinityMask = options.affinityMasks.empty() ? 0 : options.affinityMasks[index];
        thread.priority     = static_cast<uint8_t>(options.threadPriority);
    }

    for (FiberJobWorkerThread& thread : threads)
    {
        Result startResult = thread.startThread();
        if (not startResult)
        {
            SC_FIBERS_TRUST_RESULT(requestStop());
            SC_FIBERS_TRUST_RESULT(join());
            return startResult;
        }
    }
    return Result(true);
}

Result FiberJobWorkerPool::requestStop()
{
    fiberAtomicStore(stopRequested, 1);
    Result cancelResult = Result(true);
    if (poolScheduler != nullptr)
    {
        cancelResult = poolScheduler->requestCancelAll();
    }
    wakeAllWorkers();
    return cancelResult;
}

Result FiberJobWorkerPool::waitIdle()
{
    if (not isRunning() or poolScheduler == nullptr)
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidState);
    }
    while (poolScheduler->hasActiveJobs())
    {
        const uint32_t observedGeneration = wakeGeneration();
        if (poolScheduler->hasActiveJobs())
        {
            static_cast<void>(waitForWork(observedGeneration));
            // An idle observer may consume the signal intended for a worker on this shared event.
            if (poolScheduler->hasReadyJobs())
            {
                wakeAllWorkers();
            }
        }
    }
    return Result(true);
}

Result FiberJobWorkerPool::join()
{
    if (isRunning() and keepAliveWhenIdle and not isStopRequested())
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidState);
    }
    Result firstError = Result(true);
    bool   hasError   = false;
    for (FiberJobWorkerThread& thread : threads)
    {
        Result joinResult = thread.joinThread();
        if (not joinResult and not hasError)
        {
            firstError = joinResult;
            hasError   = true;
        }
        thread.pool         = nullptr;
        thread.workerIndex  = 0;
        thread.affinityMask = 0;
        thread.priority     = 0;
    }

    if (poolScheduler != nullptr)
    {
        fiberSchedulerLock(poolScheduler->queueLock);
        if (poolScheduler->workerPool == this)
        {
            poolScheduler->workerPool = nullptr;
        }
        fiberSchedulerUnlock(poolScheduler->queueLock);
        poolScheduler->releaseWorkerDeques(workers);
    }

    workers           = {};
    threads           = {};
    poolScheduler     = nullptr;
    idleSpinAttempts  = 0;
    keepAliveWhenIdle = false;
    fiberAtomicStore(stopRequested, 0);
    fiberAtomicStore(running, 0);
    SC_FIBERS_ASSERT_RELEASE(fiberAtomicLoadUInt32(preparingToWait) == 0);
    return hasError ? firstError : Result(true);
}

Result FiberJobWorkerPool::shutdown()
{
    SC_TRY(requestStop());
    return join();
}

bool FiberJobWorkerPool::isRunning() const { return fiberAtomicLoad(running) != 0; }

size_t FiberJobWorkerPool::workerCount() const { return workers.sizeInElements(); }

size_t FiberJobWorkerPool::parkedWorkerCount() const { return wakeEvent.get().parkedCount(); }

void FiberJobWorkerPool::wakeOneWorker() { wakeEvent.get().notifyOne(); }

void FiberJobWorkerPool::wakeAllWorkers() { wakeEvent.get().notifyAll(); }

void FiberJobWorkerPool::notifyPreparingWorkers()
{
    // Pair with prepareToWaitForWork so publication and park intent cannot both remain unobserved.
    fiberAtomicSequentialFence();
    if (fiberAtomicLoadUInt32(preparingToWait) != 0)
    {
        wakeEvent.get().notifyWithoutSignal();
    }
}

bool FiberJobWorkerPool::waitForWork(uint32_t observedGeneration) { return wakeEvent.get().wait(observedGeneration); }

bool FiberJobWorkerPool::waitForPreparedWork(uint32_t observedGeneration)
{
    const bool wasWoken = wakeEvent.get().wait(observedGeneration);
    cancelWaitForWork();
    return wasWoken;
}

uint32_t FiberJobWorkerPool::prepareToWaitForWork()
{
    fiberAtomicFetchAddUInt32(preparingToWait, 1);
    fiberAtomicSequentialFence();
    return wakeEvent.get().currentGeneration();
}

void FiberJobWorkerPool::cancelWaitForWork()
{
    SC_FIBERS_ASSERT_RELEASE(fiberAtomicLoadUInt32(preparingToWait) > 0);
    fiberAtomicFetchSubUInt32(preparingToWait, 1);
}

uint32_t FiberJobWorkerPool::wakeGeneration() const { return wakeEvent.get().currentGeneration(); }

bool FiberJobWorkerPool::isStopRequested() const { return fiberAtomicLoad(stopRequested) != 0; }

Result FiberJobWorkerPool::workerMain(size_t workerIndex)
{
    if (poolScheduler == nullptr or workerIndex >= workers.sizeInElements())
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidConfiguration);
    }

    FiberJobScheduler& scheduler = *poolScheduler;
    FiberJobWorker&    worker    = workers[workerIndex];
    size_t             idleSpins = 0;
    while (true)
    {
        bool ranJob = false;
        SC_TRY(scheduler.runOne(worker, workers, ranJob));
        if (ranJob)
        {
            idleSpins = 0;
            continue;
        }
        if ((not keepAliveWhenIdle or isStopRequested()) and not scheduler.hasActiveJobs())
        {
            break;
        }
        if (idleSpins < idleSpinAttempts)
        {
            idleSpins += 1;
            fiberCpuRelax();
            continue;
        }

        idleSpins                         = 0;
        const uint32_t observedGeneration = prepareToWaitForWork();
        // Stop may precede the generation snapshot; idle persistent workers must recheck it here.
        if (((keepAliveWhenIdle and not isStopRequested()) or scheduler.hasActiveJobs()) and
            not scheduler.hasReadyJobs())
        {
            const bool wasWoken = waitForPreparedWork(observedGeneration);
            static_cast<void>(wasWoken);
        }
        else
        {
            cancelWaitForWork();
        }
    }
    return Result(true);
}

FiberStack::FiberStack(Span<char> memory) : stackMemory(memory) {}

FiberStack::FiberStack(Span<char> memory, void* owner, bool mapped)
    : stackMemory(memory), stackOwner(owner), nativeStackMapping(mapped)
{}

FiberStack FiberStack::runtimeOwned(size_t sizeInBytes)
{
    FiberStack stack({});
    stack.runtimeStackSize  = sizeInBytes;
    stack.runtimeOwnedStack = true;
    return stack;
}

bool FiberStack::isRuntimeOwned() const { return runtimeOwnedStack; }

Span<char> FiberStack::memory() const { return stackMemory; }

size_t FiberStack::sizeInBytes() const { return isRuntimeOwned() ? runtimeStackSize : stackMemory.sizeInBytes(); }

size_t FiberStack::usableSizeInBytes() const
{
    if (isRuntimeOwned())
    {
        return runtimeStackSize;
    }
    if (stackMemory.data() == nullptr)
    {
        return 0;
    }
    const size_t waste = alignmentWasteInBytes();
    return waste <= stackMemory.sizeInBytes() ? stackMemory.sizeInBytes() - waste : 0;
}

size_t FiberStack::alignmentWasteInBytes() const
{
    if (stackMemory.data() == nullptr)
    {
        return 0;
    }
    const char* stackTop        = stackMemory.data() + stackMemory.sizeInBytes();
    const char* alignedStackTop = static_cast<const char*>(alignDown(const_cast<char*>(stackTop), FiberStackAlignment));
    return static_cast<size_t>(stackTop - alignedStackTop);
}

bool FiberStack::isUsable() const { return usableSizeInBytes() >= FiberStackMinimumSize; }

void FiberStack::fillHighWaterMark()
{
    if (isRuntimeOwned())
    {
        return;
    }
    char*        data       = stackMemory.data();
    const size_t usableSize = usableSizeInBytes();
    for (size_t idx = 0; idx < usableSize; ++idx)
    {
        data[idx] = FiberStackHighWaterMark;
    }
}

size_t FiberStack::highWaterUsedBytes() const
{
    if (isRuntimeOwned())
    {
        return 0;
    }
    const char*  data       = stackMemory.data();
    const size_t usableSize = usableSizeInBytes();
    if (data == nullptr or usableSize == 0)
    {
        return 0;
    }

    size_t unusedBytes = 0;
    while (unusedBytes < usableSize and data[unusedBytes] == FiberStackHighWaterMark)
    {
        unusedBytes += 1;
    }
    return usableSize - unusedBytes;
}

size_t FiberStack::highWaterUnusedBytes() const
{
    if (isRuntimeOwned())
    {
        return 0;
    }
    const size_t usableSize = usableSizeInBytes();
    const size_t usedSize   = highWaterUsedBytes();
    return usedSize <= usableSize ? usableSize - usedSize : 0;
}

FiberStackGrowthRuntime::FiberStackGrowthRuntime() = default;

FiberStackGrowthRuntime::~FiberStackGrowthRuntime() = default;

Result FiberStackGrowthRuntime::create() { return internal.get().create(); }

Result FiberStackGrowthRuntime::close() { return internal.get().close(); }

bool FiberStackGrowthRuntime::isSupported()
{
#if SC_FIBERS_HAS_ADDRESS_SANITIZER || !SC_FIBERS_HAS_STACK_GROWTH_CONTEXT
    return false;
#else
    return not fiberStackGrowthDebuggerAttached();
#endif
}

bool FiberStackGrowthRuntime::isOpen() const { return internal.get().open; }

size_t FiberStackGrowthRuntime::registeredThreadCount() const
{
    fiberStackGrowthLock();
    const size_t count = internal.get().registeredThreads;
    fiberStackGrowthUnlock();
    return count;
}

FiberStackGrowthThread::FiberStackGrowthThread() = default;

FiberStackGrowthThread::~FiberStackGrowthThread() = default;

Result FiberStackGrowthThread::create(FiberStackGrowthRuntime& runtime, Span<char> signalStackStorage)
{
    return internal.get().create(runtime.internal.get(), signalStackStorage);
}

Result FiberStackGrowthThread::close() { return internal.get().close(); }

bool FiberStackGrowthThread::isOpen() const { return internal.get().open; }

FiberVirtualStack::FiberVirtualStack() = default;

FiberVirtualStack::~FiberVirtualStack() = default;

Result FiberVirtualStack::reserve(const FiberVirtualStackOptions& options) { return internal.get().reserve(options); }

void FiberVirtualStack::release() { internal.get().release(); }

FiberStack FiberVirtualStack::stack() const
{
    const FiberVirtualStackInternal& self = internal.get();
    return FiberStack(self.stackMemory, const_cast<FiberVirtualStackInternal*>(&self), SC_PLATFORM_OPENBSD);
}

Span<char> FiberVirtualStack::memory() const { return internal.get().stackMemory; }

size_t FiberVirtualStack::usableSizeInBytes() const { return internal.get().stackMemory.sizeInBytes(); }

size_t FiberVirtualStack::reservedSizeInBytes() const { return internal.get().virtualMemory.capacity(); }

size_t FiberVirtualStack::guardSizeInBytes() const { return internal.get().guardBytes; }

bool FiberVirtualStack::isReserved() const { return internal.get().isReserved(); }

FiberStackClass::FiberStackClass() = default;

FiberStackClass::~FiberStackClass() = default;

Result FiberStackClass::reserve(const FiberStackClassOptions& options) { return internal.get().reserve(options); }

Result FiberStackClass::acquire(FiberStack& outStack) { return internal.get().acquire(outStack); }

Result FiberStackClass::release(FiberStack& stack) { return internal.get().releaseStack(stack); }

Result FiberStackClass::waitForAvailableSlot(FiberScheduler& scheduler)
{
    return internal.get().waitForAvailableSlot(scheduler);
}

void FiberStackClass::release() { internal.get().release(); }

void FiberStackClass::fillHighWaterMarks() { internal.get().fillHighWaterMarks(); }

void FiberStackClass::diagnostics(FiberStackClassDiagnostics& outDiagnostics) const
{
    internal.get().diagnostics(outDiagnostics);
}

bool FiberStackClass::isReserved() const { return internal.get().isReserved(); }

bool FiberStackClass::owns(const FiberStack& stack) const { return internal.get().owns(stack); }

size_t FiberStackClass::capacity() const
{
    FiberStackClassDiagnostics currentDiagnostics;
    diagnostics(currentDiagnostics);
    return currentDiagnostics.capacity;
}

size_t FiberStackClass::activeCount() const
{
    FiberStackClassDiagnostics currentDiagnostics;
    diagnostics(currentDiagnostics);
    return currentDiagnostics.activeStacks;
}

struct FiberAllocator::BlockHeader
{
    FiberAllocator* allocator  = nullptr;
    BlockHeader*    previous   = nullptr;
    BlockHeader*    next       = nullptr;
    size_t          blockBytes = 0;
    bool            free       = true;
};

FiberAllocator::~FiberAllocator()
{
    Result result = close();
    SC_FIBERS_ASSERT_RELEASE(result);
}

Result FiberAllocator::createFixed(Span<char> storage)
{
    if (isOpen())
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidState);
    }
    if (storage.empty())
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidConfiguration);
    }

    resetState();
    SC_TRY(initializeFixedStorage(storage));
    currentMode = FiberAllocatorMode::Fixed;
    return Result(true);
}

Result FiberAllocator::createVirtual(FiberAllocatorVirtualOptions options)
{
    if (isOpen())
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidState);
    }
    if (options.reserveBytes == 0)
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidConfiguration);
    }

    resetState();
    virtualReservedBytes  = roundUpToFiberAllocatorPageSize(options.reserveBytes);
    virtualCommittedBytes = 0;
    virtualMemory         = fiberReserveVirtualMemory(virtualReservedBytes);
    if (virtualMemory == nullptr)
    {
        resetState();
        return Result::Error(FibersResultCategory, FibersError::MemoryReservationFailed);
    }

    currentMode = FiberAllocatorMode::Virtual;
    if (options.initialCommitBytes > 0 and not ensureCommitted(options.initialCommitBytes))
    {
        releaseVirtualMemory();
        resetState();
        return Result::Error(FibersResultCategory, FibersError::MemoryCommitFailed);
    }
    return Result(true);
}

Result FiberAllocator::createMalloc()
{
    if (isOpen())
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidState);
    }
    resetState();
    currentMode = FiberAllocatorMode::Malloc;
    return Result(true);
}

Result FiberAllocator::createPolymorphic(FiberAllocatorInterface& customAllocatorInterface)
{
    if (isOpen())
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidState);
    }
    resetState();
    allocatorInterface = &customAllocatorInterface;
    currentMode        = FiberAllocatorMode::Polymorphic;
    return Result(true);
}

Result FiberAllocator::validateClose() const
{
    if (not isOpen())
    {
        return Result(true);
    }
    if (currentStatistics.bytesInUse != 0 or currentStatistics.numAllocations != currentStatistics.numReleases)
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidState);
    }
    return Result(true);
}

Result FiberAllocator::close()
{
    Result validation = validateClose();
    if (not validation)
    {
        SC_FIBERS_ASSERT_RELEASE(false);
        return validation;
    }
    if (not isOpen())
    {
        return Result(true);
    }

    releaseVirtualMemory();
    currentMode           = FiberAllocatorMode::None;
    fixedStorage          = {};
    firstBlock            = nullptr;
    allocatorInterface    = nullptr;
    virtualMemory         = nullptr;
    virtualReservedBytes  = 0;
    virtualCommittedBytes = 0;
    return Result(true);
}

void* FiberAllocator::allocate(const void* owner, size_t numBytes, size_t alignment)
{
    if (not isOpen() or numBytes == 0 or not isPowerOfTwo(alignment))
    {
        recordAllocationFailure(numBytes);
        return nullptr;
    }

    if (currentMode == FiberAllocatorMode::Fixed or currentMode == FiberAllocatorMode::Virtual)
    {
        return allocateFromBlocks(owner, numBytes, alignment);
    }

    const size_t rawBytes = numBytes + sizeof(FiberAllocationHeader) + alignment;
    void*        raw      = nullptr;
    if (currentMode == FiberAllocatorMode::Malloc)
    {
        raw = ::malloc(rawBytes);
    }
    else if (currentMode == FiberAllocatorMode::Polymorphic)
    {
        raw = allocatorInterface->allocateImpl(owner, rawBytes, alignof(FiberAllocationHeader));
    }

    if (raw == nullptr)
    {
        recordAllocationFailure(numBytes);
        return nullptr;
    }

    void*                  memory = alignPointer(static_cast<char*>(raw) + sizeof(FiberAllocationHeader), alignment);
    FiberAllocationHeader& header = fiberAllocationHeaderFromMemory(memory);
    header.allocator              = this;
    header.rawAllocation          = raw;
    header.blockHeader            = nullptr;
    header.requestedBytes         = numBytes;
    header.allocatedBytes         = rawBytes;
    header.requestedAlignment     = alignment;

    currentStatistics.numAllocations++;
    currentStatistics.requestedBytesAllocated += numBytes;
    currentStatistics.bytesInUse += rawBytes;
    if (currentStatistics.bytesInUse > currentStatistics.peakBytesInUse)
    {
        currentStatistics.peakBytesInUse = currentStatistics.bytesInUse;
    }
    return memory;
}

void FiberAllocator::release(void* memory)
{
    if (memory == nullptr)
    {
        return;
    }

    FiberAllocationHeader& header = fiberAllocationHeaderFromMemory(memory);
    SC_FIBERS_ASSERT_RELEASE(header.allocator == this);
    if (header.allocator != this)
    {
        return;
    }

    currentStatistics.numReleases++;
    currentStatistics.requestedBytesReleased += header.requestedBytes;
    SC_FIBERS_ASSERT_RELEASE(currentStatistics.bytesInUse >= header.allocatedBytes);
    currentStatistics.bytesInUse -= header.allocatedBytes;

    if (currentMode == FiberAllocatorMode::Fixed or currentMode == FiberAllocatorMode::Virtual)
    {
        releaseBlock(*static_cast<BlockHeader*>(header.blockHeader));
    }
    else if (currentMode == FiberAllocatorMode::Malloc)
    {
        ::free(header.rawAllocation);
    }
    else if (currentMode == FiberAllocatorMode::Polymorphic)
    {
        allocatorInterface->releaseImpl(header.rawAllocation);
    }
}

void FiberAllocator::releaseFromAnyAllocator(void* memory)
{
    if (memory == nullptr)
    {
        return;
    }
    FiberAllocationHeader& header = fiberAllocationHeaderFromMemory(memory);
    SC_FIBERS_ASSERT_RELEASE(header.allocator != nullptr);
    if (header.allocator != nullptr)
    {
        header.allocator->release(memory);
    }
}

FiberAllocatorMode FiberAllocator::mode() const { return currentMode; }

FiberAllocatorStatistics FiberAllocator::statistics() const { return currentStatistics; }

bool FiberAllocator::isOpen() const { return currentMode != FiberAllocatorMode::None; }

size_t FiberAllocator::used() const { return currentStatistics.bytesInUse; }

size_t FiberAllocator::capacity() const
{
    if (currentMode == FiberAllocatorMode::Fixed)
    {
        return fixedStorage.sizeInBytes();
    }
    if (currentMode == FiberAllocatorMode::Virtual)
    {
        return virtualReservedBytes;
    }
    return 0;
}

size_t FiberAllocator::peakUsed() const { return currentStatistics.peakBytesInUse; }

size_t FiberAllocator::failedAllocationSize() const { return currentStatistics.lastFailedAllocationSize; }

size_t FiberAllocator::reservedBytes() const
{
    return currentMode == FiberAllocatorMode::Virtual ? virtualReservedBytes : 0;
}

size_t FiberAllocator::committedBytes() const
{
    return currentMode == FiberAllocatorMode::Virtual ? virtualCommittedBytes : 0;
}

Result FiberAllocator::initializeFixedStorage(Span<char> storage)
{
    char* base        = storage.data();
    char* storageEnd  = base + storage.sizeInBytes();
    char* alignedBase = static_cast<char*>(alignPointer(base, alignof(BlockHeader)));
    if (alignedBase >= storageEnd or static_cast<size_t>(storageEnd - alignedBase) < sizeof(BlockHeader))
    {
        fixedStorage = storage;
        firstBlock   = nullptr;
        return Result(true);
    }

    fixedStorage           = storage;
    firstBlock             = reinterpret_cast<BlockHeader*>(alignedBase);
    firstBlock->allocator  = this;
    firstBlock->previous   = nullptr;
    firstBlock->next       = nullptr;
    firstBlock->blockBytes = static_cast<size_t>(storageEnd - alignedBase);
    firstBlock->free       = true;
    return Result(true);
}

void* FiberAllocator::allocateFromBlocks(const void*, size_t numBytes, size_t alignment)
{
    for (;;)
    {
        for (BlockHeader* block = firstBlock; block != nullptr; block = block->next)
        {
            if (not block->free)
            {
                continue;
            }

            char* blockStart = reinterpret_cast<char*>(block);
            char* blockEnd   = blockStart + block->blockBytes;
            void* memory    = alignPointer(blockStart + sizeof(BlockHeader) + sizeof(FiberAllocationHeader), alignment);
            char* headerPtr = static_cast<char*>(memory) - sizeof(FiberAllocationHeader);
            if (headerPtr < blockStart + sizeof(BlockHeader))
            {
                continue;
            }

            size_t usedBytes = static_cast<size_t>(static_cast<char*>(memory) + numBytes - blockStart);
            usedBytes        = alignSize(usedBytes, alignof(BlockHeader));
            if (blockStart + usedBytes > blockEnd)
            {
                continue;
            }

            const size_t remainingBytes = block->blockBytes - usedBytes;
            if (remainingBytes > sizeof(BlockHeader) + sizeof(FiberAllocationHeader) + alignof(BlockHeader))
            {
                BlockHeader* nextBlock = reinterpret_cast<BlockHeader*>(blockStart + usedBytes);
                nextBlock->allocator   = this;
                nextBlock->previous    = block;
                nextBlock->next        = block->next;
                nextBlock->blockBytes  = remainingBytes;
                nextBlock->free        = true;
                if (block->next != nullptr)
                {
                    block->next->previous = nextBlock;
                }
                block->next       = nextBlock;
                block->blockBytes = usedBytes;
            }

            block->free = false;

            FiberAllocationHeader& header = fiberAllocationHeaderFromMemory(memory);
            header.allocator              = this;
            header.rawAllocation          = block;
            header.blockHeader            = block;
            header.requestedBytes         = numBytes;
            header.allocatedBytes         = block->blockBytes;
            header.requestedAlignment     = alignment;

            currentStatistics.numAllocations++;
            currentStatistics.requestedBytesAllocated += numBytes;
            currentStatistics.bytesInUse += block->blockBytes;
            if (currentStatistics.bytesInUse > currentStatistics.peakBytesInUse)
            {
                currentStatistics.peakBytesInUse = currentStatistics.bytesInUse;
            }
            return memory;
        }

        if (currentMode != FiberAllocatorMode::Virtual)
        {
            recordAllocationFailure(numBytes);
            return nullptr;
        }

        const size_t previousCommittedBytes = virtualCommittedBytes;
        const size_t requestedBytes =
            previousCommittedBytes + sizeof(BlockHeader) + sizeof(FiberAllocationHeader) + alignment + numBytes;
        if (not ensureCommitted(requestedBytes) or virtualCommittedBytes == previousCommittedBytes)
        {
            recordAllocationFailure(numBytes);
            return nullptr;
        }
    }
}

void FiberAllocator::releaseBlock(BlockHeader& header)
{
    SC_FIBERS_ASSERT_RELEASE(header.allocator == this);
    header.free = true;

    if (header.next != nullptr and header.next->free)
    {
        BlockHeader* next = header.next;
        header.blockBytes += next->blockBytes;
        header.next = next->next;
        if (header.next != nullptr)
        {
            header.next->previous = &header;
        }
    }

    if (header.previous != nullptr and header.previous->free)
    {
        BlockHeader* previous = header.previous;
        previous->blockBytes += header.blockBytes;
        previous->next = header.next;
        if (previous->next != nullptr)
        {
            previous->next->previous = previous;
        }
    }
}

bool FiberAllocator::ensureCommitted(size_t sizeInBytes)
{
    if (currentMode != FiberAllocatorMode::Virtual or virtualMemory == nullptr)
    {
        return false;
    }
    if (sizeInBytes <= virtualCommittedBytes)
    {
        return true;
    }
    if (sizeInBytes > virtualReservedBytes)
    {
        return false;
    }

    const size_t previousCommittedBytes = virtualCommittedBytes;
    const size_t targetCommittedBytes   = roundUpToFiberAllocatorPageSize(sizeInBytes);
    void*        commitAddress          = static_cast<char*>(virtualMemory) + previousCommittedBytes;
    const size_t bytesToCommit          = targetCommittedBytes - previousCommittedBytes;
#if SC_PLATFORM_WINDOWS
    if (::VirtualAlloc(commitAddress, bytesToCommit, MEM_COMMIT, PAGE_READWRITE) == nullptr)
    {
        return false;
    }
#else
    if (::mprotect(commitAddress, bytesToCommit, PROT_READ | PROT_WRITE) != 0)
    {
        return false;
    }
#endif
    virtualCommittedBytes = targetCommittedBytes;

    if (firstBlock == nullptr)
    {
        firstBlock             = static_cast<BlockHeader*>(virtualMemory);
        firstBlock->allocator  = this;
        firstBlock->previous   = nullptr;
        firstBlock->next       = nullptr;
        firstBlock->blockBytes = virtualCommittedBytes;
        firstBlock->free       = true;
        return true;
    }

    BlockHeader* lastBlock = firstBlock;
    while (lastBlock->next != nullptr)
    {
        lastBlock = lastBlock->next;
    }

    const size_t addedBytes = virtualCommittedBytes - previousCommittedBytes;
    if (lastBlock->free)
    {
        lastBlock->blockBytes += addedBytes;
    }
    else
    {
        BlockHeader* nextBlock =
            reinterpret_cast<BlockHeader*>(static_cast<char*>(virtualMemory) + previousCommittedBytes);
        nextBlock->allocator  = this;
        nextBlock->previous   = lastBlock;
        nextBlock->next       = nullptr;
        nextBlock->blockBytes = addedBytes;
        nextBlock->free       = true;
        lastBlock->next       = nextBlock;
    }
    return true;
}

void FiberAllocator::releaseVirtualMemory()
{
    if (virtualMemory == nullptr)
    {
        return;
    }
#if SC_PLATFORM_WINDOWS
    const bool result = ::VirtualFree(virtualMemory, 0, MEM_RELEASE) == TRUE;
#else
    const bool result = ::munmap(virtualMemory, virtualReservedBytes) == 0;
#endif
    SC_FIBERS_ASSERT_RELEASE(result);
    virtualMemory         = nullptr;
    virtualReservedBytes  = 0;
    virtualCommittedBytes = 0;
}

void FiberAllocator::recordAllocationFailure(size_t numBytes)
{
    currentStatistics.numAllocationFailures++;
    currentStatistics.lastFailedAllocationSize = numBytes;
    if (numBytes > currentStatistics.largestFailedAllocationSize)
    {
        currentStatistics.largestFailedAllocationSize = numBytes;
    }
}

void FiberAllocator::resetState()
{
    currentMode           = FiberAllocatorMode::None;
    currentStatistics     = {};
    fixedStorage          = {};
    firstBlock            = nullptr;
    allocatorInterface    = nullptr;
    virtualMemory         = nullptr;
    virtualReservedBytes  = 0;
    virtualCommittedBytes = 0;
}

FiberContext& FiberTask::context() { return contextStorage.reinterpret_as<FiberContext>(); }

const FiberContext& FiberTask::context() const { return contextStorage.reinterpret_as<FiberContext>(); }

FiberCancellationTokenSource::FiberCancellationTokenSource() = default;

void FiberCancellationTokenSource::requestCancel() { fiberAtomicStore(requested, 1); }

void FiberCancellationTokenSource::reset() { fiberAtomicStore(requested, 0); }

Result FiberCancellationTokenSource::check() const
{
    return isCancellationRequested() ? Result::Error(FibersResultCategory, FibersError::Cancelled) : Result(true);
}

bool FiberCancellationTokenSource::isCancellationRequested() const { return fiberAtomicLoad(requested) != 0; }

FiberCancellationToken FiberCancellationTokenSource::token() const { return FiberCancellationToken(*this); }

FiberCancellationToken::FiberCancellationToken() = default;

FiberCancellationToken::FiberCancellationToken(const FiberCancellationTokenSource& tokenSource) : source(&tokenSource)
{}

Result FiberCancellationToken::check() const
{
    return isCancellationRequested() ? Result::Error(FibersResultCategory, FibersError::Cancelled) : Result(true);
}

bool FiberCancellationToken::isValid() const { return source != nullptr; }

bool FiberCancellationToken::isCancellationRequested() const
{
    return source != nullptr and source->isCancellationRequested();
}

FiberJobContext::FiberJobContext(FiberJobScheduler& scheduler, FiberJob& job)
    : jobScheduler(&scheduler), currentJob(&job)
{}

FiberJobScheduler& FiberJobContext::scheduler() const
{
    SC_FIBERS_ASSERT_RELEASE(jobScheduler != nullptr);
    return *jobScheduler;
}

FiberJob& FiberJobContext::job() const
{
    SC_FIBERS_ASSERT_RELEASE(currentJob != nullptr);
    return *currentJob;
}

bool FiberJobContext::isCancellationRequested() const
{
    SC_FIBERS_ASSERT_RELEASE(jobScheduler != nullptr);
    SC_FIBERS_ASSERT_RELEASE(currentJob != nullptr);
    return jobScheduler->isJobCancellationRequested(*currentJob);
}

Result FiberJobContext::checkCancellation() const
{
    return isCancellationRequested() ? Result::Error(FibersResultCategory, FibersError::Cancelled) : Result(true);
}

FiberJob::FiberJob() = default;

FiberJob::~FiberJob()
{
    SC_FIBERS_ASSERT_RELEASE(not isActive());
    SC_FIBERS_ASSERT_RELEASE(accountingWorker == nullptr);
}

bool FiberJob::isActive() const
{
    const FiberJobStatus currentStatus = status();
    return currentStatus == FiberJobStatus::Ready or currentStatus == FiberJobStatus::Running;
}

bool FiberJob::isCompleted() const { return status() == FiberJobStatus::Completed; }

bool FiberJob::isCancellationRequested() const
{
    const bool schedulerCancelled = isActive() and ownerScheduler != nullptr and
                                    cancelGeneration != fiberAtomicLoadUInt32(ownerScheduler->cancelGeneration);
    return schedulerCancelled or fiberTaskCancellationLoad(cancelRequested) or
           cancellationToken.isCancellationRequested();
}

FiberJobStatus FiberJob::status() const { return static_cast<FiberJobStatus>(fiberTaskStatusRawLoad(jobStatus)); }

Result FiberJob::result() const { return jobResult; }

FiberJobWorker::FiberJobWorker() = default;

FiberJobWorker::~FiberJobWorker()
{
    SC_FIBERS_ASSERT_RELEASE(not workerActive);
    SC_FIBERS_ASSERT_RELEASE(workerScheduler == nullptr);
    SC_FIBERS_ASSERT_RELEASE(localQueueScheduler == nullptr);
    SC_FIBERS_ASSERT_RELEASE(workerJob == nullptr);
    SC_FIBERS_ASSERT_RELEASE(localDeque == nullptr);
    SC_FIBERS_ASSERT_RELEASE(localDequeAllocator == nullptr);
    SC_FIBERS_ASSERT_RELEASE(localDequeCapacity == 0);
    SC_FIBERS_ASSERT_RELEASE(fiberAtomicLoadSize(localDequeTop) == 0);
    SC_FIBERS_ASSERT_RELEASE(fiberAtomicLoadSize(localDequeBottom) == 0);
}

bool FiberJobWorker::isActive() const { return workerActive; }

FiberJobScheduler* FiberJobWorker::scheduler() { return workerScheduler; }

const FiberJobScheduler* FiberJobWorker::scheduler() const { return workerScheduler; }

FiberJob* FiberJobWorker::runningJob() { return workerJob; }

const FiberJob* FiberJobWorker::runningJob() const { return workerJob; }

Result FiberJobWorker::begin(FiberJobScheduler& scheduler)
{
    if (workerActive or workerScheduler != nullptr or workerJob != nullptr)
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidState);
    }
    if (localDeque == nullptr)
    {
        return Result::Error(FibersResultCategory, FibersError::QueueUnavailable);
    }
    if (currentFiberJobWorker != nullptr)
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidState);
    }
    if (localQueueScheduler != nullptr and localQueueScheduler != &scheduler)
    {
        return Result::Error(FibersResultCategory, FibersError::WrongScheduler);
    }
    workerScheduler       = &scheduler;
    workerActive          = true;
    currentFiberJobWorker = this;
    return Result(true);
}

void FiberJobWorker::end()
{
    SC_FIBERS_ASSERT_RELEASE(currentFiberJobWorker == this);
    SC_FIBERS_ASSERT_RELEASE(workerJob == nullptr);
    currentFiberJobWorker = nullptr;
    workerActive          = false;
    workerScheduler       = nullptr;
}

struct FiberJobScheduler::QueueLockGuard
{
    explicit QueueLockGuard(const FiberJobScheduler& scheduler) : jobScheduler(scheduler)
    {
        fiberSchedulerLock(jobScheduler.queueLock);
    }

    ~QueueLockGuard() { fiberSchedulerUnlock(jobScheduler.queueLock); }

    QueueLockGuard(const QueueLockGuard&)            = delete;
    QueueLockGuard& operator=(const QueueLockGuard&) = delete;

    const FiberJobScheduler& jobScheduler;
};

struct FiberJobScheduler::CountActivationLockGuard
{
    explicit CountActivationLockGuard(const FiberJobScheduler& scheduler) : jobScheduler(scheduler)
    {
        fiberJobActivationLock(jobScheduler.countActivationLock);
    }

    void lockWorkerActivations()
    {
        if (jobScheduler.workerPool != nullptr and jobScheduler.workerPool->workers.sizeInElements() > 1)
        {
            lockedWorkers = jobScheduler.workerPool->workers;
            for (FiberJobWorker& worker : lockedWorkers)
            {
                fiberJobActivationLock(worker.countActivationLock);
            }
        }
    }

    ~CountActivationLockGuard()
    {
        for (size_t index = lockedWorkers.sizeInElements(); index != 0; --index)
        {
            fiberSchedulerUnlock(lockedWorkers[index - 1].countActivationLock);
        }
        fiberSchedulerUnlock(jobScheduler.countActivationLock);
    }

    CountActivationLockGuard(const CountActivationLockGuard&)            = delete;
    CountActivationLockGuard& operator=(const CountActivationLockGuard&) = delete;

    const FiberJobScheduler& jobScheduler;
    Span<FiberJobWorker>     lockedWorkers;
};

FiberJobScheduler::FiberJobScheduler() = default;

FiberJobScheduler::~FiberJobScheduler()
{
    SC_FIBERS_ASSERT_RELEASE(not hasActiveJobs());
    SC_FIBERS_ASSERT_RELEASE(runningJob == nullptr);
}

Result FiberJobScheduler::create(Span<FiberJob*> readyStorage)
{
    if (isOpen())
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidState);
    }
    if (readyStorage.sizeInElements() == 0)
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidConfiguration);
    }

    queueStorage = readyStorage;
    queueHead    = 0;
    queueTail    = 0;
    queueCount   = 0;
    fiberAtomicStoreSize(readyJobs, 0);
    fiberAtomicStoreSize(activeJobs, 0);
    fiberAtomicStoreUInt32(cancelGeneration, 0);
    runningJob = nullptr;
    for (FiberJob*& entry : queueStorage)
    {
        entry = nullptr;
    }
    return Result(true);
}

Result FiberJobScheduler::close()
{
    if (hasActiveJobs() or runningJob != nullptr)
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidState);
    }
    queueStorage = {};
    queueHead    = 0;
    queueTail    = 0;
    queueCount   = 0;
    fiberAtomicStoreSize(readyJobs, 0);
    return Result(true);
}

Result FiberJobScheduler::createWorkerDeques(FiberAllocator& allocator, Span<FiberJobWorker> workers,
                                             size_t capacityPerWorker)
{
    const auto resetDiagnostics = [](FiberJobWorker& worker)
    {
        worker.lastDequeCapacity  = 0;
        worker.localReadyPeakJobs = 0;
        worker.executedJobs       = 0;
        worker.claimBatches       = 0;
        worker.claimedJobs        = 0;
        worker.claimBatchPeak     = 0;
        worker.stealCursor        = 0;
        worker.stealAttempts      = 0;
        worker.stolenJobs         = 0;
        worker.failedSteals       = 0;
    };
    if (not allocator.isOpen())
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidState);
    }
    if (workers.empty())
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidConfiguration);
    }
    if (capacityPerWorker == 0)
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidConfiguration);
    }
    if (capacityPerWorker > static_cast<size_t>(-1) / sizeof(FiberJob*))
    {
        return Result::Error(FibersResultCategory, FibersError::CapacityExceeded);
    }

    size_t allocatedWorkers = 0;
    for (FiberJobWorker& worker : workers)
    {
        if (worker.localDeque != nullptr)
        {
            releaseWorkerDeques({workers.data(), allocatedWorkers});
            for (size_t index = 0; index < allocatedWorkers; ++index)
            {
                resetDiagnostics(workers[index]);
            }
            return Result::Error(FibersResultCategory, FibersError::InvalidState);
        }
        if (worker.workerActive or worker.workerScheduler != nullptr or worker.localQueueScheduler != nullptr or
            worker.workerJob != nullptr)
        {
            releaseWorkerDeques({workers.data(), allocatedWorkers});
            for (size_t index = 0; index < allocatedWorkers; ++index)
            {
                resetDiagnostics(workers[index]);
            }
            return Result::Error(FibersResultCategory, FibersError::InvalidState);
        }

        const size_t dequeBytes = capacityPerWorker * sizeof(FiberJob*);
        void*        memory     = allocator.allocate(&worker, dequeBytes, alignof(FiberJob*));
        if (memory == nullptr)
        {
            releaseWorkerDeques({workers.data(), allocatedWorkers});
            for (size_t index = 0; index < allocatedWorkers; ++index)
            {
                resetDiagnostics(workers[index]);
            }
            return Result::Error(FibersResultCategory, FibersError::AllocationFailed);
        }

        resetDiagnostics(worker);
        worker.localDeque          = static_cast<FiberJob**>(memory);
        worker.localDequeAllocator = &allocator;
        worker.localQueueScheduler = this;
        worker.localDequeCapacity  = capacityPerWorker;
        worker.lastDequeCapacity   = capacityPerWorker;
        fiberAtomicStoreSize(worker.localDequeTop, 0);
        fiberAtomicStoreSize(worker.localDequeBottom, 0);
        fiberAtomicStoreSize(worker.ownedReadyJobs, 0);
        fiberAtomicStoreSize(worker.ownedActiveJobs, 0);
        for (size_t index = 0; index < capacityPerWorker; ++index)
        {
            worker.localDeque[index] = nullptr;
        }
        allocatedWorkers += 1;
    }
    return Result(true);
}

void FiberJobScheduler::releaseWorkerDeques(Span<FiberJobWorker> workers)
{
    for (FiberJobWorker& worker : workers)
    {
        SC_FIBERS_ASSERT_RELEASE(not worker.workerActive);
        SC_FIBERS_ASSERT_RELEASE(worker.workerScheduler == nullptr);
        SC_FIBERS_ASSERT_RELEASE(worker.workerJob == nullptr);
        SC_FIBERS_ASSERT_RELEASE(fiberAtomicLoadSize(worker.localDequeTop) ==
                                 fiberAtomicLoadSize(worker.localDequeBottom));
        SC_FIBERS_ASSERT_RELEASE(fiberAtomicLoadSize(worker.ownedReadyJobs) == 0);
        SC_FIBERS_ASSERT_RELEASE(fiberAtomicLoadSize(worker.ownedActiveJobs) == 0);
        if (worker.localDeque != nullptr and worker.localDequeAllocator != nullptr)
        {
            worker.localDequeAllocator->release(worker.localDeque);
        }
        worker.localDeque          = nullptr;
        worker.localDequeAllocator = nullptr;
        worker.localQueueScheduler = nullptr;
        worker.localDequeCapacity  = 0;
        worker.distributedCounts   = false;
        fiberAtomicStoreSize(worker.localDequeTop, 0);
        fiberAtomicStoreSize(worker.localDequeBottom, 0);
    }
}

void FiberJobScheduler::workerDiagnostics(const FiberJobWorker& worker, FiberJobWorkerDiagnostics& outDiagnostics) const
{
    const size_t top              = fiberAtomicLoadSize(worker.localDequeTop);
    const size_t bottom           = fiberAtomicLoadSize(worker.localDequeBottom);
    outDiagnostics.readyJobs      = bottom >= top ? bottom - top : 0;
    outDiagnostics.readyPeakJobs  = worker.localReadyPeakJobs;
    outDiagnostics.dequeCapacity  = worker.lastDequeCapacity;
    outDiagnostics.executedJobs   = worker.executedJobs;
    outDiagnostics.claimBatches   = worker.claimBatches;
    outDiagnostics.claimedJobs    = worker.claimedJobs;
    outDiagnostics.claimBatchPeak = worker.claimBatchPeak;
    outDiagnostics.stealAttempts  = worker.stealAttempts;
    outDiagnostics.stolenJobs     = worker.stolenJobs;
    outDiagnostics.failedSteals   = worker.failedSteals;
}

bool FiberJobScheduler::tryPushWorkerDeque(FiberJobWorker& worker, FiberJob& job)
{
    SC_FIBERS_ASSERT_RELEASE(worker.localDeque != nullptr);
    SC_FIBERS_ASSERT_RELEASE(worker.localQueueScheduler == this);
    const size_t top    = fiberAtomicLoadSize(worker.localDequeTop);
    const size_t bottom = fiberAtomicLoadSize(worker.localDequeBottom);
    if (bottom - top >= worker.localDequeCapacity)
    {
        return false;
    }

    worker.localDeque[bottom % worker.localDequeCapacity] = &job;
    fiberAtomicStoreSize(worker.localDequeBottom, bottom + 1);
    const size_t workerReady = bottom + 1 - top;
    if (workerReady > worker.localReadyPeakJobs)
    {
        worker.localReadyPeakJobs = workerReady;
    }
    return true;
}

FiberJob* FiberJobScheduler::popWorkerReady(FiberJobWorker& worker)
{
    size_t bottom = fiberAtomicLoadSize(worker.localDequeBottom);
    if (bottom == fiberAtomicLoadSize(worker.localDequeTop))
    {
        return nullptr;
    }

    bottom -= 1;
    fiberAtomicStoreSize(worker.localDequeBottom, bottom);
    fiberAtomicSequentialFence();

    size_t top = fiberAtomicLoadSize(worker.localDequeTop);
    if (top > bottom)
    {
        fiberAtomicStoreSize(worker.localDequeBottom, top);
        return nullptr;
    }

    FiberJob* job = worker.localDeque[bottom % worker.localDequeCapacity];
    SC_FIBERS_ASSERT_RELEASE(job != nullptr);
    if (top == bottom)
    {
        size_t expectedTop = top;
        if (not fiberAtomicCompareExchangeSize(worker.localDequeTop, expectedTop, top + 1))
        {
            job = nullptr;
        }
        fiberAtomicStoreSize(worker.localDequeBottom, top + 1);
    }
    if (job != nullptr)
    {
        volatile size_t& readyCounter = usesDistributedAccounting(worker) ? worker.ownedReadyJobs : readyJobs;
        SC_FIBERS_ASSERT_RELEASE(fiberAtomicLoadSize(readyCounter) > 0);
        fiberAtomicFetchSubSize(readyCounter, 1);
    }
    return job;
}

FiberJob* FiberJobScheduler::stealWorkerReady(FiberJobWorker& victim)
{
    size_t top = fiberAtomicLoadSize(victim.localDequeTop);
    if (top >= fiberAtomicLoadSize(victim.localDequeBottom))
    {
        return nullptr;
    }

    FiberJob* job = victim.localDeque[top % victim.localDequeCapacity];
    SC_FIBERS_ASSERT_RELEASE(job != nullptr);
    if (not fiberAtomicCompareExchangeSize(victim.localDequeTop, top, top + 1))
    {
        return nullptr;
    }
    volatile size_t& readyCounter = usesDistributedAccounting(victim) ? victim.ownedReadyJobs : readyJobs;
    SC_FIBERS_ASSERT_RELEASE(fiberAtomicLoadSize(readyCounter) > 0);
    fiberAtomicFetchSubSize(readyCounter, 1);
    return job;
}

FiberJob* FiberJobScheduler::stealReady(FiberJobWorker& worker, Span<FiberJobWorker> workerGroup)
{
    if (workerGroup.sizeInElements() <= 1)
    {
        return nullptr;
    }

    worker.stealAttempts += 1;
    const size_t start = worker.stealCursor % workerGroup.sizeInElements();
    for (size_t offset = 0; offset < workerGroup.sizeInElements(); ++offset)
    {
        const size_t    victimIndex = (start + offset) % workerGroup.sizeInElements();
        FiberJobWorker& victim      = workerGroup[victimIndex];
        if (&victim == &worker or victim.localDeque == nullptr or victim.localQueueScheduler != this)
        {
            continue;
        }
        FiberJob* job = stealWorkerReady(victim);
        if (job != nullptr)
        {
            worker.stealCursor = (victimIndex + 1) % workerGroup.sizeInElements();
            worker.stolenJobs += 1;
            return job;
        }
    }
    worker.failedSteals += 1;
    worker.stealCursor = (start + 1) % workerGroup.sizeInElements();
    return nullptr;
}

Result FiberJobScheduler::spawn(FiberJob& job, FiberJob::Procedure procedure)
{
    return spawn(job, procedure, FiberCancellationToken());
}

Result FiberJobScheduler::spawn(FiberJob& job, FiberJob::Procedure procedure, FiberCancellationToken token)
{
    if (not isOpen())
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidState);
    }
    if (job.isActive())
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidState);
    }
    if (job.ownerPool != nullptr and (not job.poolRetained or job.status() != FiberJobStatus::Invalid))
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidState);
    }
    if (not procedure.isValid())
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidProcedure);
    }
    FiberJobWorker* worker = currentJobWorkerFor(*this);
    if (worker != nullptr and worker->localDeque != nullptr)
    {
        const size_t top    = fiberAtomicLoadSize(worker->localDequeTop);
        const size_t bottom = fiberAtomicLoadSize(worker->localDequeBottom);
        if (bottom - top < worker->localDequeCapacity)
        {
            initializeJobForSpawn(job, procedure, token);
            const bool distributedAccounting = usesDistributedAccounting(*worker);
            job.accountingWorker             = distributedAccounting ? worker : nullptr;
            // Exact accounting must be visible before the release-store publishes the deque bottom to thieves.
            if (distributedAccounting)
            {
                fiberJobAddCount(worker->ownedActiveJobs, worker->countActivationLock, 1);
                fiberJobAddCount(worker->ownedReadyJobs, worker->countActivationLock, 1);
            }
            else
            {
                fiberJobAddCount(activeJobs, countActivationLock, 1);
                fiberJobAddCount(readyJobs, countActivationLock, 1);
            }
            SC_FIBERS_ASSERT_RELEASE(tryPushWorkerDeque(*worker, job));
            if (workerPool != nullptr)
            {
                workerPool->wakeOneWorker();
            }
            return Result(true);
        }
    }

    QueueLockGuard guard(*this);
    if (job.isActive())
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidState);
    }
    if (queueCount == queueStorage.sizeInElements())
    {
        return Result::Error(FibersResultCategory, FibersError::QueueUnavailable);
    }
    initializeJobForSpawn(job, procedure, token);
    queueStorage[queueTail] = &job;
    queueTail               = (queueTail + 1) % queueStorage.sizeInElements();
    queueCount += 1;
    fiberJobAddCount(activeJobs, countActivationLock, 1);
    fiberJobAddCount(readyJobs, countActivationLock, 1);
    if (workerPool != nullptr)
    {
        workerPool->wakeOneWorker();
    }
    return Result(true);
}

Result FiberJobScheduler::spawn(Span<FiberJob> jobs, FiberJob::Procedure procedure)
{
    return spawn(jobs, procedure, FiberCancellationToken());
}

Result FiberJobScheduler::spawn(Span<FiberJob> jobs, FiberJob::Procedure procedure, FiberCancellationToken token)
{
    if (not isOpen())
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidState);
    }
    if (jobs.empty())
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidConfiguration);
    }
    if (not procedure.isValid())
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidProcedure);
    }

    FiberJobWorker* worker = currentJobWorkerFor(*this);
    if (worker != nullptr and worker->localDeque != nullptr)
    {
        const size_t top    = fiberAtomicLoadSize(worker->localDequeTop);
        const size_t bottom = fiberAtomicLoadSize(worker->localDequeBottom);
        if (bottom - top <= worker->localDequeCapacity and
            jobs.sizeInElements() <= worker->localDequeCapacity - (bottom - top))
        {
            for (FiberJob& job : jobs)
            {
                if (job.isActive())
                {
                    return Result::Error(FibersResultCategory, FibersError::InvalidState);
                }
                if (job.ownerPool != nullptr and (not job.poolRetained or job.status() != FiberJobStatus::Invalid))
                {
                    return Result::Error(FibersResultCategory, FibersError::InvalidState);
                }
            }

            const bool distributedAccounting = usesDistributedAccounting(*worker);
            size_t     offset                = 0;
            for (FiberJob& job : jobs)
            {
                initializeJobForSpawn(job, procedure, token);
                job.accountingWorker = distributedAccounting ? worker : nullptr;
                worker->localDeque[(bottom + offset) % worker->localDequeCapacity] = &job;
                offset += 1;
            }
            if (distributedAccounting)
            {
                fiberJobAddCount(worker->ownedActiveJobs, worker->countActivationLock, jobs.sizeInElements());
                fiberJobAddCount(worker->ownedReadyJobs, worker->countActivationLock, jobs.sizeInElements());
            }
            else
            {
                fiberJobAddCount(activeJobs, countActivationLock, jobs.sizeInElements());
                fiberJobAddCount(readyJobs, countActivationLock, jobs.sizeInElements());
            }
            fiberAtomicStoreSize(worker->localDequeBottom, bottom + jobs.sizeInElements());
            const size_t workerReady = bottom + jobs.sizeInElements() - top;
            if (workerReady > worker->localReadyPeakJobs)
            {
                worker->localReadyPeakJobs = workerReady;
            }
            if (workerPool != nullptr)
            {
                if (bottom == top)
                {
                    workerPool->wakeOneWorker();
                }
                else
                {
                    workerPool->notifyPreparingWorkers();
                }
            }
            return Result(true);
        }
    }

    {
        QueueLockGuard guard(*this);
        if (jobs.sizeInElements() > queueStorage.sizeInElements() - queueCount)
        {
            return Result::Error(FibersResultCategory, FibersError::QueueUnavailable);
        }
        for (FiberJob& job : jobs)
        {
            if (job.isActive())
            {
                return Result::Error(FibersResultCategory, FibersError::InvalidState);
            }
            if (job.ownerPool != nullptr and (not job.poolRetained or job.status() != FiberJobStatus::Invalid))
            {
                return Result::Error(FibersResultCategory, FibersError::InvalidState);
            }
        }
        for (FiberJob& job : jobs)
        {
            initializeJobForSpawn(job, procedure, token);
            queueStorage[queueTail] = &job;
            queueTail               = (queueTail + 1) % queueStorage.sizeInElements();
        }
        queueCount += jobs.sizeInElements();
        fiberJobAddCount(activeJobs, countActivationLock, jobs.sizeInElements());
        fiberJobAddCount(readyJobs, countActivationLock, jobs.sizeInElements());
    }
    if (workerPool != nullptr)
    {
        workerPool->wakeAllWorkers();
    }
    return Result(true);
}

void FiberJobScheduler::initializeJobForSpawn(FiberJob& job, FiberJob::Procedure procedure,
                                              FiberCancellationToken token)
{
    job.procedure         = procedure;
    job.ownerScheduler    = this;
    job.cancellationToken = token;
    job.accountingWorker  = nullptr;
    job.cancelGeneration  = fiberAtomicLoadUInt32(cancelGeneration);
    job.jobResult         = Result(true);
    fiberTaskCancellationStore(job.cancelRequested, token.isCancellationRequested());
    fiberAtomicStore(job.jobStatus, static_cast<int32_t>(FiberJobStatus::Ready));
}

Result FiberJobScheduler::runOne(bool& outRanJob)
{
    outRanJob = false;
    if (not isOpen())
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidState);
    }
    FiberJob* job = nullptr;
    {
        QueueLockGuard guard(*this);
        if (runningJob != nullptr)
        {
            return Result::Error(FibersResultCategory, FibersError::InvalidState);
        }
        if (queueCount == 0)
        {
            return Result(true);
        }

        job                     = queueStorage[queueHead];
        queueStorage[queueHead] = nullptr;
        queueHead               = (queueHead + 1) % queueStorage.sizeInElements();
        queueCount -= 1;
        runningJob = job;
        SC_FIBERS_ASSERT_RELEASE(fiberAtomicLoadSize(readyJobs) > 0);
        fiberAtomicFetchSubSize(readyJobs, 1);
    }
    SC_FIBERS_ASSERT_RELEASE(job != nullptr);
    SC_FIBERS_ASSERT_RELEASE(job->ownerScheduler == this);
    SC_FIBERS_ASSERT_RELEASE(job->status() == FiberJobStatus::Ready);

    fiberAtomicStore(job->jobStatus, static_cast<int32_t>(FiberJobStatus::Running));
    FiberJobContext context(*this, *job);
    const Result result = isJobCancellationRequested(*job) ? Result::Error(FibersResultCategory, FibersError::Cancelled)
                                                           : job->procedure(context);
    outRanJob           = true;
    return complete(*job, result);
}

Result FiberJobScheduler::runOne(FiberJobWorker& worker, Span<FiberJobWorker> workerGroup, bool& outRanJob)
{
    static constexpr size_t MaxClaimBatch = 256;

    outRanJob = false;
    if (not isOpen())
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidState);
    }
    SC_TRY(worker.begin(*this));

    FiberJob* job = popWorkerReady(worker);
    if (job == nullptr)
    {
        QueueLockGuard guard(*this);
        if (queueCount != 0)
        {
            const bool distributedAccounting = usesDistributedAccounting(worker);
            size_t     claimedJobs           = 0;
            job                              = queueStorage[queueHead];
            queueStorage[queueHead]          = nullptr;
            queueHead                        = (queueHead + 1) % queueStorage.sizeInElements();
            queueCount -= 1;
            claimedJobs += 1;

            const size_t localTop      = fiberAtomicLoadSize(worker.localDequeTop);
            const size_t localBottom   = fiberAtomicLoadSize(worker.localDequeBottom);
            const size_t localCapacity = worker.localDequeCapacity - (localBottom - localTop);
            size_t       transferred   = 0;
            while (workerGroup.sizeInElements() > 1 and queueCount != 0 and claimedJobs < MaxClaimBatch and
                   transferred < localCapacity)
            {
                FiberJob* localJob      = queueStorage[queueHead];
                queueStorage[queueHead] = nullptr;
                queueHead               = (queueHead + 1) % queueStorage.sizeInElements();
                queueCount -= 1;
                localJob->accountingWorker = distributedAccounting ? &worker : nullptr;
                worker.localDeque[(localBottom + transferred) % worker.localDequeCapacity] = localJob;
                transferred += 1;
                claimedJobs += 1;
            }
            job->accountingWorker = distributedAccounting ? &worker : nullptr;
            if (distributedAccounting)
            {
                // Charge the destination before releasing the source's ownership.
                fiberJobAddCount(worker.ownedActiveJobs, worker.countActivationLock, claimedJobs);
                fiberJobAddCount(worker.ownedReadyJobs, worker.countActivationLock, transferred);
                const size_t previousReady  = fiberAtomicFetchSubSize(readyJobs, claimedJobs);
                const size_t previousActive = fiberAtomicFetchSubSize(activeJobs, claimedJobs);
                SC_FIBERS_ASSERT_RELEASE(previousReady >= claimedJobs);
                SC_FIBERS_ASSERT_RELEASE(previousActive >= claimedJobs);
            }
            else
            {
                SC_FIBERS_ASSERT_RELEASE(fiberAtomicLoadSize(readyJobs) > 0);
                fiberAtomicFetchSubSize(readyJobs, 1);
            }
            if (transferred != 0)
            {
                fiberAtomicStoreSize(worker.localDequeBottom, localBottom + transferred);
                const size_t workerReady = localBottom + transferred - localTop;
                if (workerReady > worker.localReadyPeakJobs)
                {
                    worker.localReadyPeakJobs = workerReady;
                }
            }
            worker.claimBatches += 1;
            worker.claimedJobs += claimedJobs;
            if (claimedJobs > worker.claimBatchPeak)
            {
                worker.claimBatchPeak = claimedJobs;
            }
        }
    }
    if (job == nullptr)
    {
        job = stealReady(worker, workerGroup);
    }
    if (job == nullptr)
    {
        worker.end();
        return Result(true);
    }

    SC_FIBERS_ASSERT_RELEASE(job->ownerScheduler == this);
    SC_FIBERS_ASSERT_RELEASE(job->status() == FiberJobStatus::Ready);
    worker.workerJob = job;
    fiberAtomicStore(job->jobStatus, static_cast<int32_t>(FiberJobStatus::Running));
    FiberJobContext context(*this, *job);
    const Result    procedureResult = isJobCancellationRequested(*job)
                                          ? Result::Error(FibersResultCategory, FibersError::Cancelled)
                                          : job->procedure(context);
    outRanJob                       = true;
    const Result runResult          = complete(*job, procedureResult);
    worker.executedJobs += 1;
    worker.end();
    return runResult;
}

Result FiberJobScheduler::run()
{
    while (hasReadyJobs())
    {
        bool ranJob = false;
        SC_TRY(runOne(ranJob));
        if (not ranJob)
        {
            return Result::Error(FibersResultCategory, FibersError::UnexpectedWorkerState);
        }
    }
    return Result(true);
}

Result FiberJobScheduler::run(FiberJobWorker& worker, Span<FiberJobWorker> workerGroup)
{
    while (hasReadyJobs())
    {
        bool ranJob = false;
        SC_TRY(runOne(worker, workerGroup, ranJob));
        if (not ranJob)
        {
            return Result::Error(FibersResultCategory, FibersError::NoProgress);
        }
    }
    return Result(true);
}

Result FiberJobScheduler::shutdown()
{
    SC_TRY(requestCancelAll());
    return run();
}

Result FiberJobScheduler::requestCancel(FiberJob& job)
{
    if (not job.isActive())
    {
        return Result(true);
    }
    if (job.ownerScheduler != this)
    {
        return Result::Error(FibersResultCategory, FibersError::WrongScheduler);
    }
    fiberTaskCancellationStore(job.cancelRequested, true);
    return Result(true);
}

Result FiberJobScheduler::requestCancel(FiberCancellationTokenSource& tokenSource)
{
    tokenSource.requestCancel();
    QueueLockGuard guard(*this);
    for (FiberJob* job : queueStorage)
    {
        if (job != nullptr and job->cancellationToken.source == &tokenSource)
        {
            fiberTaskCancellationStore(job->cancelRequested, true);
        }
    }
    if (runningJob != nullptr and runningJob->cancellationToken.source == &tokenSource)
    {
        fiberTaskCancellationStore(runningJob->cancelRequested, true);
    }
    return Result(true);
}

Result FiberJobScheduler::requestCancelAll()
{
    fiberAtomicFetchAddUInt32(cancelGeneration, 1);
    return Result(true);
}

bool FiberJobScheduler::isOpen() const { return queueStorage.sizeInElements() != 0; }

bool FiberJobScheduler::hasReadyJobs() const { return readyJobCount() != 0; }

bool FiberJobScheduler::hasActiveJobs() const { return activeJobCount() != 0; }

size_t FiberJobScheduler::capacity() const { return queueStorage.sizeInElements(); }

size_t FiberJobScheduler::readyJobCount() const
{
    size_t ready = fiberAtomicLoadSize(readyJobs);
    if (workerPool != nullptr and workerPool->workers.sizeInElements() > 1)
    {
        for (const FiberJobWorker& worker : workerPool->workers)
        {
            ready += fiberAtomicLoadSize(worker.ownedReadyJobs);
        }
        if (ready == 0)
        {
            return confirmedJobCount(true);
        }
    }
    return ready;
}

size_t FiberJobScheduler::activeJobCount() const
{
    size_t active = fiberAtomicLoadSize(activeJobs);
    if (workerPool != nullptr and workerPool->workers.sizeInElements() > 1)
    {
        for (const FiberJobWorker& worker : workerPool->workers)
        {
            active += fiberAtomicLoadSize(worker.ownedActiveJobs);
        }
        if (active == 0)
        {
            return confirmedJobCount(false);
        }
    }
    return active;
}

size_t FiberJobScheduler::confirmedJobCount(bool ready) const
{
    CountActivationLockGuard guard(*this);
    size_t                   total = fiberAtomicLoadSize(ready ? readyJobs : activeJobs);
    if (workerPool != nullptr and workerPool->workers.sizeInElements() > 1)
    {
        for (const FiberJobWorker& worker : workerPool->workers)
        {
            total += fiberAtomicLoadSize(ready ? worker.ownedReadyJobs : worker.ownedActiveJobs);
        }
    }
    // Even positive final-completion scans hold the global gate to import earlier final decrements.
    if (total != 0)
    {
        return total;
    }
    guard.lockWorkerActivations();
    total = fiberAtomicLoadSize(ready ? readyJobs : activeJobs);
    for (const FiberJobWorker& worker : guard.lockedWorkers)
    {
        total += fiberAtomicLoadSize(ready ? worker.ownedReadyJobs : worker.ownedActiveJobs);
    }
    return total;
}

FiberJob* FiberJobScheduler::currentJob()
{
    FiberJobWorker* worker = currentJobWorkerFor(*this);
    return worker != nullptr ? worker->workerJob : runningJob;
}

Result FiberJobScheduler::complete(FiberJob& job, Result result)
{
    FiberJobWorker* worker           = currentJobWorkerFor(*this);
    FiberJobWorker* accountingWorker = job.accountingWorker;
    if (worker != nullptr)
    {
        SC_FIBERS_ASSERT_RELEASE(worker->workerJob == &job);
    }
    else
    {
        SC_FIBERS_ASSERT_RELEASE(runningJob == &job);
    }
    SC_FIBERS_ASSERT_RELEASE(accountingWorker != nullptr ? fiberAtomicLoadSize(accountingWorker->ownedActiveJobs) > 0
                                                         : fiberAtomicLoadSize(activeJobs) > 0);
    job.jobResult         = result;
    job.procedure         = FiberJob::Procedure();
    job.cancellationToken = FiberCancellationToken();
    fiberTaskCancellationStore(job.cancelRequested, false);
    fiberAtomicStore(job.jobStatus, static_cast<int32_t>(FiberJobStatus::Completed));
    if (job.originGroup != nullptr)
    {
        job.originGroup->complete(job);
    }
    if (worker != nullptr)
    {
        worker->workerJob = nullptr;
    }
    else
    {
        QueueLockGuard guard(*this);
        runningJob = nullptr;
    }
    job.accountingWorker        = nullptr;
    const size_t previousActive = accountingWorker != nullptr
                                      ? fiberAtomicFetchSubSize(accountingWorker->ownedActiveJobs, 1)
                                      : fiberAtomicFetchSubSize(activeJobs, 1);
    SC_FIBERS_ASSERT_RELEASE(previousActive > 0);
    // Serialize final-domain confirmations so the last completer imports earlier decrements before scanning.
    if (previousActive == 1 and workerPool != nullptr and confirmedJobCount(false) == 0)
    {
        workerPool->wakeAllWorkers();
    }
    return Result(true);
}

bool FiberJobScheduler::isWorkerStopRequested() const
{
    return workerPool != nullptr and workerPool->isStopRequested();
}

bool FiberJobScheduler::isJobCancellationRequested(const FiberJob& job) const
{
    const bool schedulerCancelled = job.cancelGeneration != fiberAtomicLoadUInt32(cancelGeneration);
    const bool tokenCancelled =
        job.cancellationToken.source != nullptr and fiberAtomicLoad(job.cancellationToken.source->requested) != 0;
    return schedulerCancelled or fiberTaskCancellationLoad(job.cancelRequested) or tokenCancelled;
}

bool FiberJobScheduler::usesDistributedAccounting(const FiberJobWorker& worker) const
{
    return worker.distributedCounts and worker.localQueueScheduler == this;
}

struct FiberJobClassInternal
{
    FiberAllocator* allocator = nullptr;
    FiberJob*       jobs      = nullptr;
    FiberJobPool*   boundPool = nullptr;
    size_t          maxJobs   = 0;

    ~FiberJobClassInternal()
    {
        Result result = close();
        SC_FIBERS_ASSERT_RELEASE(result);
    }

    Result create(FiberAllocator& jobAllocator, const FiberJobClassOptions& options)
    {
        if (isOpen())
        {
            return Result::Error(FibersResultCategory, FibersError::InvalidState);
        }
        if (not jobAllocator.isOpen())
        {
            return Result::Error(FibersResultCategory, FibersError::InvalidState);
        }
        if (options.maxJobs == 0)
        {
            return Result::Error(FibersResultCategory, FibersError::InvalidConfiguration);
        }
        if (options.maxJobs > static_cast<size_t>(-1) / sizeof(FiberJob))
        {
            return Result::Error(FibersResultCategory, FibersError::CapacityExceeded);
        }

        FiberJob* jobStorage =
            static_cast<FiberJob*>(jobAllocator.allocate(this, options.maxJobs * sizeof(FiberJob), alignof(FiberJob)));
        if (jobStorage == nullptr)
        {
            return Result::Error(FibersResultCategory, FibersError::AllocationFailed);
        }

        allocator = &jobAllocator;
        jobs      = jobStorage;
        maxJobs   = options.maxJobs;
        for (size_t index = 0; index < maxJobs; ++index)
        {
            placementNew(jobs[index]);
        }
        return Result(true);
    }

    Result bind(FiberJobPool& pool, Span<FiberJob>& outJobs)
    {
        outJobs = {};
        if (not isOpen() or boundPool != nullptr)
        {
            return Result::Error(FibersResultCategory, FibersError::InvalidState);
        }
        boundPool = &pool;
        outJobs   = {jobs, maxJobs};
        return Result(true);
    }

    Result unbind(FiberJobPool& pool)
    {
        if (boundPool != &pool)
        {
            return Result::Error(FibersResultCategory, FibersError::InvalidState);
        }
        boundPool = nullptr;
        return Result(true);
    }

    Result validateClose() const
    {
        return boundPool == nullptr ? Result(true) : Result::Error(FibersResultCategory, FibersError::InvalidState);
    }

    Result close()
    {
        SC_TRY(validateClose());
        if (not isOpen())
        {
            return Result(true);
        }
        for (size_t index = 0; index < maxJobs; ++index)
        {
            jobs[index].~FiberJob();
        }
        allocator->release(jobs);
        allocator = nullptr;
        jobs      = nullptr;
        maxJobs   = 0;
        return Result(true);
    }

    void diagnostics(FiberJobClassDiagnostics& outDiagnostics) const
    {
        outDiagnostics.capacity = maxJobs;
        outDiagnostics.bound    = boundPool != nullptr;
    }

    bool isOpen() const { return allocator != nullptr; }

    bool owns(const FiberJob& job) const
    {
        if (not isOpen())
        {
            return false;
        }
        const size_t jobAddress   = reinterpret_cast<size_t>(&job);
        const size_t firstAddress = reinterpret_cast<size_t>(jobs);
        const size_t endAddress   = firstAddress + maxJobs * sizeof(FiberJob);
        if (jobAddress < firstAddress or jobAddress >= endAddress)
        {
            return false;
        }
        return (jobAddress - firstAddress) % sizeof(FiberJob) == 0;
    }
};

static_assert(sizeof(FiberJobClassInternal) <= FiberJobClassDefinition::Default,
              "Increase FiberJobClassDefinition opaque storage size");

template <>
void FiberJobClassOpaque::construct(Handle& buffer)
{
    placementNew(buffer.reinterpret_as<Object>());
}

template <>
void FiberJobClassOpaque::destruct(Object& obj)
{
    obj.~Object();
}

FiberJobClass::FiberJobClass() = default;

FiberJobClass::~FiberJobClass() = default;

Result FiberJobClass::create(FiberAllocator& allocator, const FiberJobClassOptions& options)
{
    return internal.get().create(allocator, options);
}

Result FiberJobClass::validateClose() const { return internal.get().validateClose(); }

Result FiberJobClass::close() { return internal.get().close(); }

void FiberJobClass::diagnostics(FiberJobClassDiagnostics& outDiagnostics) const
{
    internal.get().diagnostics(outDiagnostics);
}

bool FiberJobClass::isOpen() const { return internal.get().isOpen(); }

bool FiberJobClass::owns(const FiberJob& job) const { return internal.get().owns(job); }

size_t FiberJobClass::capacity() const
{
    FiberJobClassDiagnostics currentDiagnostics;
    diagnostics(currentDiagnostics);
    return currentDiagnostics.capacity;
}

FiberJobPool::FiberJobPool() = default;

FiberJobPool::~FiberJobPool()
{
    SC_FIBERS_ASSERT_RELEASE(not isOpen());
    SC_FIBERS_ASSERT_RELEASE(retainedJobs == 0);
}

Result FiberJobPool::create(Span<FiberJob> jobStorage)
{
    if (isOpen())
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidState);
    }
    if (jobStorage.sizeInElements() == 0)
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidConfiguration);
    }
    for (FiberJob& job : jobStorage)
    {
        if (job.isActive() or job.ownerPool != nullptr)
        {
            return Result::Error(FibersResultCategory, FibersError::InvalidState);
        }
    }

    jobs             = jobStorage;
    availableHead    = nullptr;
    retainedJobs     = 0;
    peakRetainedJobs = 0;
    for (size_t index = jobs.sizeInElements(); index > 0; --index)
    {
        FiberJob& job         = jobs[index - 1];
        job.ownerPool         = this;
        job.ownerScheduler    = nullptr;
        job.nextAvailable     = availableHead;
        job.originGroup       = nullptr;
        job.nextGroup         = nullptr;
        job.poolRetained      = false;
        job.procedure         = FiberJob::Procedure();
        job.jobResult         = Result(true);
        job.cancellationToken = FiberCancellationToken();
        fiberTaskCancellationStore(job.cancelRequested, false);
        fiberAtomicStore(job.jobStatus, static_cast<int32_t>(FiberJobStatus::Invalid));
        availableHead = &job;
    }
    return Result(true);
}

Result FiberJobPool::create(FiberJobClass& newJobClass)
{
    if (isOpen())
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidState);
    }
    Span<FiberJob> jobStorage;
    SC_TRY(newJobClass.internal.get().bind(*this, jobStorage));
    Result createResult = create(jobStorage);
    if (not createResult)
    {
        SC_FIBERS_TRUST_RESULT(newJobClass.internal.get().unbind(*this));
        return createResult;
    }
    jobClass = &newJobClass;
    return Result(true);
}

Result FiberJobPool::close()
{
    if (retainedJobs != 0)
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidState);
    }
    if (jobClass != nullptr)
    {
        SC_TRY(jobClass->internal.get().unbind(*this));
    }
    for (FiberJob& job : jobs)
    {
        SC_FIBERS_ASSERT_RELEASE(not job.isActive());
        SC_FIBERS_ASSERT_RELEASE(not job.poolRetained);
        job.ownerPool     = nullptr;
        job.nextAvailable = nullptr;
    }
    jobs             = {};
    jobClass         = nullptr;
    availableHead    = nullptr;
    peakRetainedJobs = 0;
    return Result(true);
}

Result FiberJobPool::spawn(FiberJobScheduler& scheduler, FiberJob::Procedure procedure, FiberJob*& outJob)
{
    return spawn(scheduler, procedure, FiberCancellationToken(), outJob);
}

Result FiberJobPool::spawn(FiberJobScheduler& scheduler, FiberJob::Procedure procedure, FiberCancellationToken token,
                           FiberJob*& outJob)
{
    outJob        = nullptr;
    FiberJob* job = nullptr;
    SC_TRY(acquire(job));
    Result spawnResult = scheduler.spawn(*job, procedure, token);
    if (not spawnResult)
    {
        releaseAcquired(*job);
        return spawnResult;
    }
    recordPublished();
    outJob = job;
    return Result(true);
}

Result FiberJobPool::release(FiberJob& job)
{
    fiberSchedulerLock(poolLock);
    if (job.ownerPool != this or not job.poolRetained)
    {
        fiberSchedulerUnlock(poolLock);
        return Result::Error(FibersResultCategory, FibersError::InvalidState);
    }
    if (not job.isCompleted())
    {
        fiberSchedulerUnlock(poolLock);
        return Result::Error(FibersResultCategory, FibersError::InvalidState);
    }
    if (job.originGroup != nullptr)
    {
        fiberSchedulerUnlock(poolLock);
        return Result::Error(FibersResultCategory, FibersError::InvalidState);
    }
    releaseAcquiredUnlocked(job);
    fiberSchedulerUnlock(poolLock);
    return Result(true);
}

bool FiberJobPool::isOpen() const { return jobs.sizeInElements() != 0; }

bool FiberJobPool::owns(const FiberJob& job) const { return job.ownerPool == this; }

size_t FiberJobPool::capacity() const { return jobs.sizeInElements(); }

size_t FiberJobPool::retainedCount() const
{
    fiberSchedulerLock(poolLock);
    const size_t result = retainedJobs;
    fiberSchedulerUnlock(poolLock);
    return result;
}

size_t FiberJobPool::availableCount() const
{
    fiberSchedulerLock(poolLock);
    const size_t result = capacity() - retainedJobs;
    fiberSchedulerUnlock(poolLock);
    return result;
}

void FiberJobPool::diagnostics(FiberJobPoolDiagnostics& outDiagnostics) const
{
    fiberSchedulerLock(poolLock);
    outDiagnostics.capacity         = capacity();
    outDiagnostics.retainedJobs     = retainedJobs;
    outDiagnostics.availableJobs    = capacity() - retainedJobs;
    outDiagnostics.peakRetainedJobs = peakRetainedJobs;
    fiberSchedulerUnlock(poolLock);
}

Result FiberJobPool::acquire(FiberJob*& outJob)
{
    outJob = nullptr;
    fiberSchedulerLock(poolLock);
    if (not isOpen())
    {
        fiberSchedulerUnlock(poolLock);
        return Result::Error(FibersResultCategory, FibersError::InvalidState);
    }
    if (availableHead == nullptr)
    {
        fiberSchedulerUnlock(poolLock);
        return Result::Error(FibersResultCategory, FibersError::SlotUnavailable);
    }

    FiberJob* job      = availableHead;
    availableHead      = job->nextAvailable;
    job->nextAvailable = nullptr;
    job->poolRetained  = true;
    retainedJobs += 1;
    outJob = job;
    fiberSchedulerUnlock(poolLock);
    return Result(true);
}

void FiberJobPool::releaseAcquired(FiberJob& job)
{
    fiberSchedulerLock(poolLock);
    releaseAcquiredUnlocked(job);
    fiberSchedulerUnlock(poolLock);
}

void FiberJobPool::releaseAcquiredUnlocked(FiberJob& job)
{
    SC_FIBERS_ASSERT_RELEASE(job.ownerPool == this);
    SC_FIBERS_ASSERT_RELEASE(job.poolRetained);
    SC_FIBERS_ASSERT_RELEASE(retainedJobs > 0);
    job.procedure         = FiberJob::Procedure();
    job.ownerScheduler    = nullptr;
    job.cancellationToken = FiberCancellationToken();
    job.jobResult         = Result(true);
    job.originGroup       = nullptr;
    job.nextGroup         = nullptr;
    fiberTaskCancellationStore(job.cancelRequested, false);
    fiberAtomicStore(job.jobStatus, static_cast<int32_t>(FiberJobStatus::Invalid));
    job.poolRetained  = false;
    job.nextAvailable = availableHead;
    availableHead     = &job;
    retainedJobs -= 1;
}

void FiberJobPool::recordPublished()
{
    fiberSchedulerLock(poolLock);
    if (retainedJobs > peakRetainedJobs)
    {
        peakRetainedJobs = retainedJobs;
    }
    fiberSchedulerUnlock(poolLock);
}

FiberJobGroup::FiberJobGroup(FiberJobScheduler& scheduler) : jobScheduler(scheduler) {}

FiberJobGroup::~FiberJobGroup()
{
    SC_FIBERS_ASSERT_RELEASE(jobHead == nullptr);
    SC_FIBERS_ASSERT_RELEASE(pendingJobs == 0);
    SC_FIBERS_ASSERT_RELEASE(totalJobs == 0);
}

Result FiberJobGroup::spawn(FiberJobPool& pool, FiberJob::Procedure procedure, FiberJob** outJob)
{
    return spawn(pool, procedure, FiberCancellationToken(), outJob);
}

Result FiberJobGroup::spawn(FiberJobPool& pool, FiberJob::Procedure procedure, FiberCancellationToken token,
                            FiberJob** outJob)
{
    if (outJob != nullptr)
    {
        *outJob = nullptr;
    }
    fiberSchedulerLock(groupLock);
    Result prepareResult = prepareSpawn();
    if (not prepareResult)
    {
        fiberSchedulerUnlock(groupLock);
        return prepareResult;
    }

    FiberJob* job           = nullptr;
    Result    acquireResult = pool.acquire(job);
    if (not acquireResult)
    {
        fiberSchedulerUnlock(groupLock);
        return acquireResult;
    }

    // Establish completion ownership before a future worker can claim the published job.
    linkJob(*job);
    Result spawnResult = jobScheduler.spawn(*job, procedure, token);
    if (not spawnResult)
    {
        unlinkSpawnFailure(*job);
        pool.releaseAcquired(*job);
        fiberSchedulerUnlock(groupLock);
        return spawnResult;
    }
    pool.recordPublished();
    if (outJob != nullptr)
    {
        *outJob = job;
    }
    fiberSchedulerUnlock(groupLock);
    return Result(true);
}

Result FiberJobGroup::run()
{
    while (pendingCount() != 0)
    {
        bool ranJob = false;
        SC_TRY(jobScheduler.runOne(ranJob));
        if (not ranJob)
        {
            return Result::Error(FibersResultCategory, FibersError::NoProgress);
        }
    }
    return Result(true);
}

Result FiberJobGroup::requestCancel()
{
    fiberSchedulerLock(groupLock);
    FiberJob* job = jobHead;
    while (job != nullptr)
    {
        if (job->isActive())
        {
            Result cancelResult = jobScheduler.requestCancel(*job);
            if (not cancelResult)
            {
                fiberSchedulerUnlock(groupLock);
                return cancelResult;
            }
        }
        job = job->nextGroup;
    }
    fiberSchedulerUnlock(groupLock);
    return Result(true);
}

Result FiberJobGroup::reset()
{
    fiberSchedulerLock(groupLock);
    if (pendingJobs != 0)
    {
        fiberSchedulerUnlock(groupLock);
        return Result::Error(FibersResultCategory, FibersError::InvalidState);
    }

    FiberJob* job = jobHead;
    while (job != nullptr)
    {
        FiberJob* next = job->nextGroup;
        SC_FIBERS_ASSERT_RELEASE(job->originGroup == this);
        SC_FIBERS_ASSERT_RELEASE(job->ownerPool != nullptr);
        job->originGroup     = nullptr;
        job->nextGroup       = nullptr;
        Result releaseResult = job->ownerPool->release(*job);
        if (not releaseResult)
        {
            fiberSchedulerUnlock(groupLock);
            return releaseResult;
        }
        job = next;
    }
    jobHead   = nullptr;
    totalJobs = 0;
    fiberSchedulerUnlock(groupLock);
    return Result(true);
}

size_t FiberJobGroup::pendingCount() const
{
    fiberSchedulerLock(groupLock);
    const size_t result = pendingJobs;
    fiberSchedulerUnlock(groupLock);
    return result;
}

size_t FiberJobGroup::jobCount() const
{
    fiberSchedulerLock(groupLock);
    const size_t result = totalJobs;
    fiberSchedulerUnlock(groupLock);
    return result;
}

size_t FiberJobGroup::countErrors() const
{
    fiberSchedulerLock(groupLock);
    size_t    errors = 0;
    FiberJob* job    = jobHead;
    while (job != nullptr)
    {
        if (job->isCompleted() and not job->result())
        {
            errors += 1;
        }
        job = job->nextGroup;
    }
    fiberSchedulerUnlock(groupLock);
    return errors;
}

Result FiberJobGroup::collectErrors(Span<FiberJobGroupError> errors, size_t& outErrors) const
{
    fiberSchedulerLock(groupLock);
    outErrors     = 0;
    FiberJob* job = jobHead;
    while (job != nullptr)
    {
        if (job->isCompleted() and not job->result())
        {
            if (outErrors >= errors.sizeInElements())
            {
                fiberSchedulerUnlock(groupLock);
                return Result::Error(FibersResultCategory, FibersError::GroupStorageTooSmall);
            }
            errors[outErrors].job    = job;
            errors[outErrors].result = job->result();
            outErrors += 1;
        }
        job = job->nextGroup;
    }
    fiberSchedulerUnlock(groupLock);
    return Result(true);
}

Result FiberJobGroup::prepareSpawn() const
{
    return jobHead != nullptr and pendingJobs == 0 ? Result::Error(FibersResultCategory, FibersError::GroupNotReset)
                                                   : Result(true);
}

void FiberJobGroup::linkJob(FiberJob& job)
{
    SC_FIBERS_ASSERT_RELEASE(job.originGroup == nullptr);
    SC_FIBERS_ASSERT_RELEASE(job.nextGroup == nullptr);
    job.originGroup = this;
    job.nextGroup   = jobHead;
    jobHead         = &job;
    pendingJobs += 1;
    totalJobs += 1;
}

void FiberJobGroup::unlinkSpawnFailure(FiberJob& job)
{
    SC_FIBERS_ASSERT_RELEASE(jobHead == &job);
    SC_FIBERS_ASSERT_RELEASE(job.originGroup == this);
    SC_FIBERS_ASSERT_RELEASE(pendingJobs > 0);
    SC_FIBERS_ASSERT_RELEASE(totalJobs > 0);
    jobHead         = job.nextGroup;
    job.originGroup = nullptr;
    job.nextGroup   = nullptr;
    pendingJobs -= 1;
    totalJobs -= 1;
}

void FiberJobGroup::complete(FiberJob& job)
{
    fiberSchedulerLock(groupLock);
    SC_FIBERS_ASSERT_RELEASE(job.originGroup == this);
    SC_FIBERS_ASSERT_RELEASE(pendingJobs > 0);
    pendingJobs -= 1;
    fiberSchedulerUnlock(groupLock);
}

void FiberScheduler::taskEntry(void* userData)
{
    FiberTask&      task      = *static_cast<FiberTask*>(userData);
    FiberScheduler& scheduler = *task.scheduler;

    Result result = task.procedure(scheduler);
    scheduler.finishCurrentTask(task, result);

    FiberWorker* worker = static_cast<FiberWorker*>(task.runningWorker);
    SC_FIBERS_ASSERT_RELEASE(worker != nullptr);
    SC_FIBERS_ASSERT_RELEASE(worker->scheduler() == &scheduler);
    FiberContextOperations::switchToAndFinish(task.context(), worker->rootContext());
}

FiberTask::FiberTask() = default;

FiberTask::~FiberTask()
{
    SC_FIBERS_ASSERT_RELEASE(not isActive());
    SC_FIBERS_ASSERT_RELEASE(originGroup == nullptr);
}

bool FiberTask::isValid() const { return status() != FiberTaskStatus::Invalid; }

bool FiberTask::isStarted() const
{
    const FiberTaskStatus currentStatus = status();
    return currentStatus != FiberTaskStatus::Invalid and currentStatus != FiberTaskStatus::Ready;
}

bool FiberTask::isCompleted() const
{
    const FiberTaskStatus currentStatus = status();
    return currentStatus == FiberTaskStatus::Completing or currentStatus == FiberTaskStatus::Completed;
}

bool FiberTask::isActive() const
{
    const FiberTaskStatus currentStatus = status();
    return currentStatus == FiberTaskStatus::Ready or currentStatus == FiberTaskStatus::Running or
           currentStatus == FiberTaskStatus::Waiting or currentStatus == FiberTaskStatus::Completing;
}

bool FiberTask::isCancellationRequested() const
{
    return fiberTaskCancellationLoad(cancelRequested) or cancellationToken.isCancellationRequested();
}

FiberTaskStatus FiberTask::status() const { return fiberTaskStatusLoad(taskStatus); }

Result FiberTask::result() const { return taskResult; }

void FiberTask::setUserData(void* data) { taskUserData = data; }

void* FiberTask::userData() const { return taskUserData; }

struct FiberTaskClassInternal
{
    FiberAllocator* allocator  = nullptr;
    FiberTask*      tasks      = nullptr;
    uint8_t*        taskStates = nullptr;

    FiberAvailabilityQueue availabilityQueue;
    FiberTaskPool*         boundPool = nullptr;

    size_t maxTasks        = 0;
    size_t activeTasks     = 0;
    size_t peakActiveTasks = 0;
    size_t nextTask        = 0;

    ~FiberTaskClassInternal()
    {
        Result result = close();
        SC_FIBERS_ASSERT_RELEASE(result);
    }

    Result create(FiberAllocator& taskAllocator, const FiberTaskClassOptions& options)
    {
        if (isOpen())
        {
            return Result::Error(FibersResultCategory, FibersError::InvalidState);
        }
        if (not taskAllocator.isOpen())
        {
            return Result::Error(FibersResultCategory, FibersError::InvalidState);
        }
        if (options.maxTasks == 0)
        {
            return Result::Error(FibersResultCategory, FibersError::InvalidConfiguration);
        }
        if (options.maxTasks > static_cast<size_t>(-1) / sizeof(FiberTask))
        {
            return Result::Error(FibersResultCategory, FibersError::CapacityExceeded);
        }

        uint8_t* states = static_cast<uint8_t*>(taskAllocator.allocate(this, options.maxTasks, alignof(uint8_t)));
        if (states == nullptr)
        {
            return Result::Error(FibersResultCategory, FibersError::AllocationFailed);
        }

        FiberTask* taskStorage = static_cast<FiberTask*>(
            taskAllocator.allocate(this, options.maxTasks * sizeof(FiberTask), alignof(FiberTask)));
        if (taskStorage == nullptr)
        {
            taskAllocator.release(states);
            return Result::Error(FibersResultCategory, FibersError::AllocationFailed);
        }

        allocator       = &taskAllocator;
        tasks           = taskStorage;
        taskStates      = states;
        maxTasks        = options.maxTasks;
        activeTasks     = 0;
        peakActiveTasks = 0;
        nextTask        = 0;
        for (size_t idx = 0; idx < maxTasks; ++idx)
        {
            taskStates[idx] = 0;
            placementNew(tasks[idx]);
        }
        return Result(true);
    }

    Result acquire(FiberTask*& outTask)
    {
        outTask = nullptr;
        fiberSchedulerLock(availabilityQueue.lock);
        if (not isOpen())
        {
            fiberSchedulerUnlock(availabilityQueue.lock);
            return Result::Error(FibersResultCategory, FibersError::InvalidState);
        }
        for (size_t offset = 0; offset < maxTasks; ++offset)
        {
            const size_t index = (nextTask + offset) % maxTasks;
            if (taskStates[index] != 0)
            {
                continue;
            }

            taskStates[index] = 1;
            activeTasks += 1;
            if (activeTasks > peakActiveTasks)
            {
                peakActiveTasks = activeTasks;
            }
            nextTask = (index + 1) % maxTasks;
            outTask  = &tasks[index];
            fiberSchedulerUnlock(availabilityQueue.lock);
            return Result(true);
        }
        fiberSchedulerUnlock(availabilityQueue.lock);
        return Result::Error(FibersResultCategory, FibersError::SlotUnavailable);
    }

    Result releaseTask(FiberTask& task)
    {
        fiberSchedulerLock(availabilityQueue.lock);
        const size_t index = indexOf(task);
        if (index >= maxTasks)
        {
            fiberSchedulerUnlock(availabilityQueue.lock);
            return Result::Error(FibersResultCategory, FibersError::WrongOwner);
        }
        if (taskStates[index] == 0)
        {
            fiberSchedulerUnlock(availabilityQueue.lock);
            return Result::Error(FibersResultCategory, FibersError::InvalidState);
        }
        if (task.isActive())
        {
            fiberSchedulerUnlock(availabilityQueue.lock);
            return Result::Error(FibersResultCategory, FibersError::InvalidState);
        }
        if (task.originGroup != nullptr)
        {
            fiberSchedulerUnlock(availabilityQueue.lock);
            return Result::Error(FibersResultCategory, FibersError::InvalidState);
        }

        taskStates[index] = 0;
        SC_FIBERS_ASSERT_RELEASE(activeTasks > 0);
        activeTasks -= 1;
        nextTask = index;
        fiberSchedulerUnlock(availabilityQueue.lock);
        return availabilityQueue.notifyOneIfAvailable(hasAvailableSlot, this);
    }

    Result waitForAvailableSlot(FiberScheduler& scheduler)
    {
        if (not isOpen())
        {
            return Result::Error(FibersResultCategory, FibersError::InvalidState);
        }
        return availabilityQueue.wait(scheduler, hasAvailableSlot, this);
    }

    Result bind(FiberTaskPool& pool)
    {
        fiberSchedulerLock(availabilityQueue.lock);
        if (not isOpen() or activeTasks != 0 or boundPool != nullptr)
        {
            fiberSchedulerUnlock(availabilityQueue.lock);
            return Result::Error(FibersResultCategory, FibersError::InvalidState);
        }
        boundPool = &pool;
        fiberSchedulerUnlock(availabilityQueue.lock);
        return Result(true);
    }

    Result unbind(FiberTaskPool& pool)
    {
        fiberSchedulerLock(availabilityQueue.lock);
        if (boundPool != &pool or activeTasks != 0 or availabilityQueue.hasWaitersUnlocked())
        {
            fiberSchedulerUnlock(availabilityQueue.lock);
            return Result::Error(FibersResultCategory, FibersError::InvalidState);
        }
        boundPool = nullptr;
        fiberSchedulerUnlock(availabilityQueue.lock);
        return Result(true);
    }

    Result validateClose() const
    {
        fiberSchedulerLock(availabilityQueue.lock);
        const bool canClose = activeTasks == 0 and not availabilityQueue.hasWaitersUnlocked() and boundPool == nullptr;
        fiberSchedulerUnlock(availabilityQueue.lock);
        return canClose ? Result(true) : Result::Error(FibersResultCategory, FibersError::InvalidState);
    }

    Result close()
    {
        SC_TRY(validateClose());
        if (not isOpen())
        {
            return Result(true);
        }

        for (size_t idx = 0; idx < maxTasks; ++idx)
        {
            tasks[idx].~FiberTask();
        }
        allocator->release(tasks);
        allocator->release(taskStates);
        reset();
        return Result(true);
    }

    void diagnostics(FiberTaskClassDiagnostics& outDiagnostics) const
    {
        fiberSchedulerLock(availabilityQueue.lock);
        outDiagnostics.capacity        = maxTasks;
        outDiagnostics.activeTasks     = activeTasks;
        outDiagnostics.availableTasks  = maxTasks - activeTasks;
        outDiagnostics.peakActiveTasks = peakActiveTasks;
        fiberSchedulerUnlock(availabilityQueue.lock);
    }

    bool isOpen() const { return allocator != nullptr; }

    static bool hasAvailableSlot(const void* owner)
    {
        const FiberTaskClassInternal& self = *static_cast<const FiberTaskClassInternal*>(owner);
        return self.isOpen() and self.activeTasks < self.maxTasks;
    }

    bool owns(const FiberTask& task) const { return indexOf(task) < maxTasks; }

    size_t indexOf(const FiberTask& task) const
    {
        if (not isOpen())
        {
            return maxTasks;
        }
        const size_t taskAddress  = reinterpret_cast<size_t>(&task);
        const size_t firstAddress = reinterpret_cast<size_t>(tasks);
        const size_t endAddress   = firstAddress + maxTasks * sizeof(FiberTask);
        if (taskAddress < firstAddress or taskAddress >= endAddress)
        {
            return maxTasks;
        }
        const size_t offset = taskAddress - firstAddress;
        return offset % sizeof(FiberTask) == 0 ? offset / sizeof(FiberTask) : maxTasks;
    }

    void reset()
    {
        allocator       = nullptr;
        tasks           = nullptr;
        taskStates      = nullptr;
        maxTasks        = 0;
        activeTasks     = 0;
        peakActiveTasks = 0;
        nextTask        = 0;
        boundPool       = nullptr;
    }
};

static_assert(sizeof(FiberTaskClassInternal) <= FiberTaskClassDefinition::Default,
              "Increase FiberTaskClassDefinition opaque storage size");

template <>
void FiberTaskClassOpaque::construct(Handle& buffer)
{
    placementNew(buffer.reinterpret_as<Object>());
}

template <>
void FiberTaskClassOpaque::destruct(Object& obj)
{
    obj.~Object();
}

FiberTaskClass::FiberTaskClass() = default;

FiberTaskClass::~FiberTaskClass() = default;

Result FiberTaskClass::create(FiberAllocator& allocator, const FiberTaskClassOptions& options)
{
    return internal.get().create(allocator, options);
}

Result FiberTaskClass::acquire(FiberTask*& outTask) { return internal.get().acquire(outTask); }

Result FiberTaskClass::release(FiberTask& task) { return internal.get().releaseTask(task); }

Result FiberTaskClass::waitForAvailableSlot(FiberScheduler& scheduler)
{
    return internal.get().waitForAvailableSlot(scheduler);
}

Result FiberTaskClass::validateClose() const { return internal.get().validateClose(); }

Result FiberTaskClass::close() { return internal.get().close(); }

void FiberTaskClass::diagnostics(FiberTaskClassDiagnostics& outDiagnostics) const
{
    internal.get().diagnostics(outDiagnostics);
}

bool FiberTaskClass::isOpen() const { return internal.get().isOpen(); }

bool FiberTaskClass::owns(const FiberTask& task) const { return internal.get().owns(task); }

size_t FiberTaskClass::capacity() const
{
    FiberTaskClassDiagnostics currentDiagnostics;
    diagnostics(currentDiagnostics);
    return currentDiagnostics.capacity;
}

size_t FiberTaskClass::activeCount() const
{
    FiberTaskClassDiagnostics currentDiagnostics;
    diagnostics(currentDiagnostics);
    return currentDiagnostics.activeTasks;
}

size_t FiberTaskClass::availableCount() const
{
    FiberTaskClassDiagnostics currentDiagnostics;
    diagnostics(currentDiagnostics);
    return currentDiagnostics.availableTasks;
}

FiberCounter::FiberCounter() = default;

FiberCounter::~FiberCounter()
{
    SC_FIBERS_ASSERT_RELEASE(waitingHead == nullptr);
    SC_FIBERS_ASSERT_RELEASE(waitingTail == nullptr);
}

size_t FiberCounter::value() const { return fiberAtomicLoadSize(counterValue); }

static Result fiberTaskGroupSpawnOptions(const FiberTaskSpawnOptions& input, FiberCounter& counter,
                                         FiberTaskSpawnOptions& output)
{
    if (input.counter != nullptr)
    {
        return Result::Error(FibersResultCategory, FibersError::WrongOwner);
    }
    output         = input;
    output.counter = &counter;
    return Result(true);
}

FiberTaskGroup::FiberTaskGroup(FiberScheduler& fiberScheduler) : scheduler(fiberScheduler) {}

FiberTaskGroup::~FiberTaskGroup()
{
    Result result = reset();
    SC_FIBERS_ASSERT_RELEASE(result);
}

Result FiberTaskGroup::spawn(FiberTask& task, FiberStack& stack, FiberTask::Procedure procedure)
{
    FiberTaskSpawnOptions options;
    SC_TRY(fiberTaskGroupSpawnOptions(options, counter, options));
    options.originGroup = this;
    SC_TRY(prepareSpawn());
    return scheduler.spawn(task, stack, procedure, options);
}

Result FiberTaskGroup::spawn(FiberTask& task, FiberStack& stack, FiberTask::Procedure procedure,
                             FiberCancellationToken token)
{
    FiberTaskSpawnOptions options;
    options.cancellationToken = token;
    SC_TRY(fiberTaskGroupSpawnOptions(options, counter, options));
    options.originGroup = this;
    SC_TRY(prepareSpawn());
    return scheduler.spawn(task, stack, procedure, options);
}

Result FiberTaskGroup::spawn(FiberTask& task, FiberStack& stack, FiberTask::Procedure procedure,
                             const FiberTaskSpawnOptions& options)
{
    FiberTaskSpawnOptions groupOptions;
    SC_TRY(fiberTaskGroupSpawnOptions(options, counter, groupOptions));
    groupOptions.originGroup = this;
    SC_TRY(prepareSpawn());
    return scheduler.spawn(task, stack, procedure, groupOptions);
}

Result FiberTaskGroup::spawn(FiberTaskPool& pool, FiberTask::Procedure procedure, FiberTask** outTask)
{
    if (outTask != nullptr)
    {
        *outTask = nullptr;
    }
    SC_TRY(prepareSpawn());
    FiberTask*            task = nullptr;
    FiberTaskSpawnOptions options;
    SC_TRY(fiberTaskGroupSpawnOptions(options, counter, options));
    options.originGroup = this;
    SC_TRY(pool.spawn(scheduler, procedure, options, &task));
    SC_FIBERS_ASSERT_RELEASE(task != nullptr);
    if (outTask != nullptr)
    {
        *outTask = task;
    }
    return Result(true);
}

Result FiberTaskGroup::spawn(FiberTaskPool& pool, FiberTask::Procedure procedure, FiberCancellationToken token,
                             FiberTask** outTask)
{
    if (outTask != nullptr)
    {
        *outTask = nullptr;
    }
    SC_TRY(prepareSpawn());
    FiberTask*            task = nullptr;
    FiberTaskSpawnOptions options;
    options.cancellationToken = token;
    SC_TRY(fiberTaskGroupSpawnOptions(options, counter, options));
    options.originGroup = this;
    SC_TRY(pool.spawn(scheduler, procedure, options, &task));
    SC_FIBERS_ASSERT_RELEASE(task != nullptr);
    if (outTask != nullptr)
    {
        *outTask = task;
    }
    return Result(true);
}

Result FiberTaskGroup::spawn(FiberTaskPool& pool, FiberTask::Procedure procedure, const FiberTaskSpawnOptions& options,
                             FiberTask** outTask)
{
    if (outTask != nullptr)
    {
        *outTask = nullptr;
    }
    SC_TRY(prepareSpawn());
    FiberTaskSpawnOptions groupOptions;
    SC_TRY(fiberTaskGroupSpawnOptions(options, counter, groupOptions));
    groupOptions.originGroup = this;

    FiberTask* task = nullptr;
    SC_TRY(pool.spawn(scheduler, procedure, groupOptions, &task));
    SC_FIBERS_ASSERT_RELEASE(task != nullptr);
    if (outTask != nullptr)
    {
        *outTask = task;
    }
    return Result(true);
}

Result FiberTaskGroup::wait() { return scheduler.wait(counter); }

Result FiberTaskGroup::waitAll(Result* outFirstError)
{
    SC_TRY(wait());
    return findFirstError(outFirstError);
}

Result FiberTaskGroup::waitAllCancelOnParentCancel(Result* outFirstError)
{
    Result waitResult = wait();
    if (not waitResult)
    {
        if (scheduler.currentTask() != nullptr and scheduler.isCurrentTaskCancellationRequested())
        {
            Result cancelResult = cancelAll();
            Result drainResult  = scheduler.waitUninterruptible(counter);
            SC_TRY(cancelResult);
            SC_TRY(drainResult);
        }
        return waitResult;
    }
    return findFirstError(outFirstError);
}

Result FiberTaskGroup::waitCancelOnError(Result* outFirstError)
{
    if (scheduler.currentTask() != nullptr)
    {
        return Result::Error(FibersResultCategory, FibersError::WrongExecutionContext);
    }

    Result firstError = Result(true);
    bool   hasError   = false;
    while (counter.value() != 0)
    {
        SC_TRY(scheduler.runOnce());
        if (not hasError)
        {
            Result error = findFirstError(nullptr);
            if (not error)
            {
                firstError = error;
                hasError   = true;
                SC_TRY(cancelAll());
            }
        }
    }

    Result finalError = findFirstError(outFirstError);
    if (hasError)
    {
        if (outFirstError != nullptr)
        {
            *outFirstError = firstError;
        }
        return firstError;
    }
    return finalError;
}

Result FiberTaskGroup::cancelAll()
{
    FiberTask* task = taskHead;
    while (task != nullptr)
    {
        if (task->isActive())
        {
            SC_TRY(scheduler.requestCancel(*task));
        }
        task = task->nextGroup;
    }
    return Result(true);
}

Result FiberTaskGroup::reset()
{
    if (counter.value() != 0)
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidState);
    }

    FiberTask* task = taskHead;
    taskHead        = nullptr;
    while (task != nullptr)
    {
        FiberTask* next = task->nextGroup;
        SC_FIBERS_ASSERT_RELEASE(task->originGroup == this);
        SC_FIBERS_ASSERT_RELEASE(task->isCompleted());

        FiberTaskPool*  pool      = task->originPool;
        FiberTaskClass* taskClass = task->originTaskClass;
        task->nextGroup           = nullptr;
        task->originGroup         = nullptr;
        task->originPool          = nullptr;
        task->originTaskClass     = nullptr;

        if (taskClass != nullptr)
        {
            SC_FIBERS_TRUST_RESULT(taskClass->release(*task));
        }
        if (pool != nullptr)
        {
            FiberCounter* availableCounter = pool->popAvailabilityWaiterForNotification();
            if (availableCounter != nullptr)
            {
                SC_FIBERS_TRUST_RESULT(scheduler.done(*availableCounter));
            }
        }
        task = next;
    }
    return Result(true);
}

size_t FiberTaskGroup::pending() const { return counter.value(); }

size_t FiberTaskGroup::countErrors() const
{
    size_t     count = 0;
    FiberTask* task  = taskHead;
    while (task != nullptr)
    {
        if (task->isCompleted() and not task->result())
        {
            count++;
        }
        task = task->nextGroup;
    }
    return count;
}

Result FiberTaskGroup::collectErrors(Span<FiberTaskGroupError> errors, size_t& outErrors) const
{
    outErrors       = 0;
    FiberTask* task = taskHead;
    while (task != nullptr)
    {
        if (task->isCompleted() and not task->result())
        {
            if (outErrors >= errors.sizeInElements())
            {
                return Result::Error(FibersResultCategory, FibersError::GroupStorageTooSmall);
            }
            errors[outErrors].task   = task;
            errors[outErrors].result = task->result();
            outErrors++;
        }
        task = task->nextGroup;
    }
    return Result(true);
}

Result FiberTaskGroup::prepareSpawn() const
{
    return taskHead != nullptr and counter.value() == 0
               ? Result::Error(FibersResultCategory, FibersError::GroupNotReset)
               : Result(true);
}

void FiberTaskGroup::linkTask(FiberTask& task)
{
    SC_FIBERS_ASSERT_RELEASE(task.originGroup == this);
    SC_FIBERS_ASSERT_RELEASE(task.nextGroup == nullptr);
    task.nextGroup = taskHead;
    taskHead       = &task;
}

Result FiberTaskGroup::findFirstError(Result* outFirstError) const
{
    FiberTask* task = taskHead;
    while (task != nullptr)
    {
        if (task->isCompleted() and not task->result())
        {
            if (outFirstError != nullptr)
            {
                *outFirstError = task->result();
            }
            return task->result();
        }
        task = task->nextGroup;
    }
    if (outFirstError != nullptr)
    {
        *outFirstError = Result(true);
    }
    return Result(true);
}

FiberTaskPool::FiberTaskPool() = default;

FiberTaskPool::FiberTaskPool(Span<FiberTask> taskStorage, Span<char> stackStorage, size_t stackSizeInBytes)
    : tasks(taskStorage), stacks(stackStorage), stackSize(stackSizeInBytes)
{}

FiberTaskPool::~FiberTaskPool()
{
    SC_FIBERS_ASSERT_RELEASE(availabilityWaitHead == nullptr);
    SC_FIBERS_ASSERT_RELEASE(availabilityWaitTail == nullptr);
    SC_FIBERS_ASSERT_RELEASE(taskClass == nullptr);
    SC_FIBERS_ASSERT_RELEASE(stackClass == nullptr);
}

Result FiberTaskPool::create(FiberTaskClass& newTaskClass, FiberStackClass& newStackClass)
{
    if (taskClass != nullptr or stackClass != nullptr or tasks.sizeInElements() != 0 or stacks.sizeInBytes() != 0 or
        stackSize != 0)
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidState);
    }
    SC_TRY(newTaskClass.internal.get().bind(*this));
    Result stackBindResult = newStackClass.internal.get().bind(*this);
    if (not stackBindResult)
    {
        SC_FIBERS_TRUST_RESULT(newTaskClass.internal.get().unbind(*this));
        return stackBindResult;
    }
    taskClass  = &newTaskClass;
    stackClass = &newStackClass;
    return Result(true);
}

Result FiberTaskPool::close()
{
    if (taskClass == nullptr and stackClass == nullptr)
    {
        return Result(true);
    }
    if (taskClass == nullptr or stackClass == nullptr)
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidConfiguration);
    }

    SC_TRY(taskClass->internal.get().unbind(*this));
    Result stackUnbindResult = stackClass->internal.get().unbind(*this);
    if (not stackUnbindResult)
    {
        SC_FIBERS_TRUST_RESULT(taskClass->internal.get().bind(*this));
        return stackUnbindResult;
    }
    taskClass  = nullptr;
    stackClass = nullptr;
    return Result(true);
}

Result FiberTaskPool::spawn(FiberScheduler& scheduler, FiberTask::Procedure procedure, FiberTask** outTask,
                            FiberCounter* counter)
{
    FiberTaskSpawnOptions options;
    options.counter = counter;
    return spawn(scheduler, procedure, options, outTask);
}

Result FiberTaskPool::spawn(FiberScheduler& scheduler, FiberTask::Procedure procedure, FiberCancellationToken token,
                            FiberTask** outTask, FiberCounter* counter)
{
    FiberTaskSpawnOptions options;
    options.cancellationToken = token;
    options.counter           = counter;
    return spawn(scheduler, procedure, options, outTask);
}

Result FiberTaskPool::spawn(FiberScheduler& scheduler, FiberTask::Procedure procedure,
                            const FiberTaskSpawnOptions& options, FiberTask** outTask)
{
    if (outTask != nullptr)
    {
        *outTask = nullptr;
    }
    if (taskClass != nullptr and stackClass != nullptr)
    {
        FiberTask* task = nullptr;
        SC_TRY(taskClass->acquire(task));

        FiberStack stack({});
        Result     stackAcquireResult = stackClass->acquire(stack);
        if (not stackAcquireResult)
        {
            SC_FIBERS_TRUST_RESULT(taskClass->release(*task));
            return stackAcquireResult;
        }

        FiberTaskSpawnOptions poolOptions = options;
        poolOptions.originTaskClass       = taskClass;
        poolOptions.originStackClass      = stackClass;
        Result spawnResult                = scheduler.spawn(*task, stack, procedure, poolOptions);
        if (not spawnResult)
        {
            SC_FIBERS_TRUST_RESULT(stackClass->release(stack));
            SC_FIBERS_TRUST_RESULT(taskClass->release(*task));
            return spawnResult;
        }
        if (outTask != nullptr)
        {
            *outTask = task;
        }
        return Result(true);
    }
    if (stackSize == 0)
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidConfiguration);
    }

    const size_t numTasks  = capacity();
    FiberTask*   task      = nullptr;
    size_t       taskIndex = 0;
    for (size_t offset = 0; offset < numTasks; ++offset)
    {
        const size_t candidateIndex = (nextTask + offset) % numTasks;
        FiberTask&   candidate      = tasks[candidateIndex];
        if (not candidate.isActive() and candidate.originGroup == nullptr)
        {
            task      = &candidate;
            taskIndex = candidateIndex;
            break;
        }
    }
    if (task == nullptr)
    {
        return Result::Error(FibersResultCategory, FibersError::SlotUnavailable);
    }

    if ((taskIndex + 1) * stackSize > stacks.sizeInBytes())
    {
        return Result::Error(FibersResultCategory, FibersError::StorageTooSmall);
    }

    Span<char> stackMemory;
    if (not stacks.sliceStartLength(taskIndex * stackSize, stackSize, stackMemory))
        return Result::Error(FibersResultCategory, FibersError::StorageTooSmall);

    FiberTaskSpawnOptions poolOptions = options;
    poolOptions.originPool            = this;

    FiberStack stack(stackMemory);
    SC_TRY(scheduler.spawn(*task, stack, procedure, poolOptions));
    nextTask = (taskIndex + 1) % numTasks;
    if (outTask != nullptr)
    {
        *outTask = task;
    }
    return Result(true);
}

size_t FiberTaskPool::capacity() const
{
    if (taskClass != nullptr and stackClass != nullptr)
    {
        const size_t taskCapacity  = taskClass->capacity();
        const size_t stackCapacity = stackClass->capacity();
        return taskCapacity < stackCapacity ? taskCapacity : stackCapacity;
    }
    if (stackSize == 0)
    {
        return 0;
    }
    const size_t stackCapacity = stacks.sizeInBytes() / stackSize;
    return tasks.sizeInElements() < stackCapacity ? tasks.sizeInElements() : stackCapacity;
}

size_t FiberTaskPool::activeCount() const
{
    if (taskClass != nullptr and stackClass != nullptr)
    {
        return taskClass->activeCount();
    }
    const size_t numTasks = capacity();
    size_t       active   = 0;
    for (size_t idx = 0; idx < numTasks; ++idx)
    {
        if (tasks[idx].isActive() or tasks[idx].originGroup != nullptr)
        {
            active++;
        }
    }
    return active;
}

size_t FiberTaskPool::availableCount() const
{
    if (taskClass != nullptr and stackClass != nullptr)
    {
        const size_t taskAvailable  = taskClass->availableCount();
        const size_t stackAvailable = stackClass->capacity() - stackClass->activeCount();
        return taskAvailable < stackAvailable ? taskAvailable : stackAvailable;
    }
    const size_t numTasks = capacity();
    const size_t active   = activeCount();
    return numTasks >= active ? numTasks - active : 0;
}

bool FiberTaskPool::hasAvailableTask() const { return availableCount() != 0; }

void FiberTaskPool::diagnostics(FiberTaskPoolDiagnostics& outDiagnostics) const
{
    outDiagnostics                = FiberTaskPoolDiagnostics();
    outDiagnostics.capacity       = capacity();
    outDiagnostics.activeTasks    = activeCount();
    outDiagnostics.availableTasks = availableCount();
    outDiagnostics.classBacked    = taskClass != nullptr and stackClass != nullptr;

    if (outDiagnostics.classBacked)
    {
        taskClass->diagnostics(outDiagnostics.taskClass);
        stackClass->diagnostics(outDiagnostics.stackClass);
        return;
    }

    outDiagnostics.taskClass.capacity    = tasks.sizeInElements();
    outDiagnostics.taskClass.activeTasks = outDiagnostics.activeTasks;
    outDiagnostics.taskClass.availableTasks =
        tasks.sizeInElements() >= outDiagnostics.activeTasks ? tasks.sizeInElements() - outDiagnostics.activeTasks : 0;

    const size_t stackCapacity                   = stackSize == 0 ? 0 : stacks.sizeInBytes() / stackSize;
    const size_t stackBytes                      = stackCapacity * stackSize;
    outDiagnostics.stackClass.capacity           = stackCapacity;
    outDiagnostics.stackClass.activeStacks       = outDiagnostics.activeTasks;
    outDiagnostics.stackClass.stackSizeInBytes   = stackSize;
    outDiagnostics.stackClass.reservedSizeBytes  = stackBytes;
    outDiagnostics.stackClass.committedSizeBytes = stackBytes;
    outDiagnostics.stackClass.peakCommittedBytes = stackBytes;
}

Result FiberTaskPool::waitForSpawnCapacity(FiberScheduler& scheduler) { return waitForAvailableTasks(scheduler, 1); }

Result FiberTaskPool::waitForAvailableTask(FiberScheduler& scheduler) { return waitForAvailableTasks(scheduler, 1); }

Result FiberTaskPool::waitForAvailableTasks(FiberScheduler& scheduler, size_t minimumAvailable)
{
    if (minimumAvailable == 0 or minimumAvailable > capacity())
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidConfiguration);
    }
    if (taskClass != nullptr and stackClass != nullptr)
    {
        while (availableCount() < minimumAvailable)
        {
            if (taskClass->availableCount() < minimumAvailable)
            {
                SC_TRY(taskClass->waitForAvailableSlot(scheduler));
            }
            if (stackClass->capacity() - stackClass->activeCount() < minimumAvailable)
            {
                SC_TRY(stackClass->waitForAvailableSlot(scheduler));
            }
        }
        return Result(true);
    }

    WaitNode node;
    node.minimumAvailable = minimumAvailable;
    scheduler.add(node.counter);

    fiberSchedulerLock(primitiveLock);
    if (availableCount() >= minimumAvailable)
    {
        fiberSchedulerUnlock(primitiveLock);
        SC_FIBERS_TRUST_RESULT(scheduler.done(node.counter));
        return Result(true);
    }
    queueAvailabilityWaiter(node);
    fiberSchedulerUnlock(primitiveLock);

    Result waitResult = scheduler.wait(node.counter);
    fiberSchedulerLock(primitiveLock);
    if (not waitResult and not node.notified)
    {
        SC_FIBERS_ASSERT_RELEASE(removeAvailabilityWaiter(node));
        fiberSchedulerUnlock(primitiveLock);
        SC_FIBERS_TRUST_RESULT(scheduler.done(node.counter));
        return waitResult;
    }
    fiberSchedulerUnlock(primitiveLock);

    if (not waitResult)
    {
        FiberCounter* nextCounter = popAvailabilityWaiterForNotification();
        if (nextCounter != nullptr)
        {
            SC_TRY(scheduler.done(*nextCounter));
        }
    }
    return waitResult;
}

size_t FiberTaskPool::stackSizeInBytes() const
{
    if (stackClass != nullptr)
    {
        FiberStackClassDiagnostics diagnostics;
        stackClass->diagnostics(diagnostics);
        return diagnostics.stackSizeInBytes;
    }
    return stackSize;
}

void FiberTaskPool::fillHighWaterMarks()
{
    if (stackClass != nullptr)
    {
        stackClass->fillHighWaterMarks();
        return;
    }
    const size_t numStacks = capacity();
    for (size_t idx = 0; idx < numStacks; ++idx)
    {
        FiberStack stack({nullptr, 0});
        if (stackAt(idx, stack))
        {
            stack.fillHighWaterMark();
        }
    }
}

Result FiberTaskPool::stackHighWaterUsedBytes(size_t stackIndex, size_t& outBytes) const
{
    if (stackClass != nullptr)
    {
        return Result::Error(FibersResultCategory, FibersError::OperationUnsupported);
    }
    FiberStack stack({nullptr, 0});
    SC_TRY(stackAt(stackIndex, stack));
    outBytes = stack.highWaterUsedBytes();
    return Result(true);
}

Result FiberTaskPool::stackHighWaterUnusedBytes(size_t stackIndex, size_t& outBytes) const
{
    if (stackClass != nullptr)
    {
        return Result::Error(FibersResultCategory, FibersError::OperationUnsupported);
    }
    FiberStack stack({nullptr, 0});
    SC_TRY(stackAt(stackIndex, stack));
    outBytes = stack.highWaterUnusedBytes();
    return Result(true);
}

void FiberTaskPool::queueAvailabilityWaiter(WaitNode& node)
{
    node.next = nullptr;
    if (availabilityWaitTail == nullptr)
    {
        availabilityWaitHead = &node;
        availabilityWaitTail = &node;
    }
    else
    {
        availabilityWaitTail->next = &node;
        availabilityWaitTail       = &node;
    }
}

FiberCounter* FiberTaskPool::popAvailabilityWaiterForNotification()
{
    fiberSchedulerLock(primitiveLock);
    WaitNode* node = availabilityWaitHead;
    if (node == nullptr or availableCount() < node->minimumAvailable)
    {
        fiberSchedulerUnlock(primitiveLock);
        return nullptr;
    }
    availabilityWaitHead = node->next;
    node->next           = nullptr;
    if (availabilityWaitHead == nullptr)
    {
        availabilityWaitTail = nullptr;
    }
    node->notified = true;
    fiberSchedulerUnlock(primitiveLock);
    return &node->counter;
}

bool FiberTaskPool::removeAvailabilityWaiter(WaitNode& node)
{
    WaitNode* previous = nullptr;
    WaitNode* current  = availabilityWaitHead;
    while (current != nullptr)
    {
        WaitNode* next = current->next;
        if (current == &node)
        {
            if (previous == nullptr)
            {
                availabilityWaitHead = next;
            }
            else
            {
                previous->next = next;
            }
            if (availabilityWaitTail == &node)
            {
                availabilityWaitTail = previous;
            }
            node.next = nullptr;
            return true;
        }
        previous = current;
        current  = next;
    }
    return false;
}

Result FiberTaskPool::stackAt(size_t stackIndex, FiberStack& outStack) const
{
    if (stackIndex >= capacity())
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidConfiguration);
    }
    Span<char> stackMemory;
    if (not stacks.sliceStartLength(stackIndex * stackSize, stackSize, stackMemory))
        return Result::Error(FibersResultCategory, FibersError::StorageTooSmall);
    outStack = FiberStack(stackMemory);
    return Result(true);
}

FiberEvent::FiberEvent(bool initialSignaled) : signaled(initialSignaled) {}

FiberEvent::~FiberEvent()
{
    SC_FIBERS_ASSERT_RELEASE(waitHead == nullptr);
    SC_FIBERS_ASSERT_RELEASE(waitTail == nullptr);
}

Result FiberEvent::wait(FiberScheduler& scheduler)
{
    if (scheduler.currentTask() == nullptr)
    {
        return Result::Error(FibersResultCategory, FibersError::WrongExecutionContext);
    }
    fiberSchedulerLock(primitiveLock);
    if (signaled)
    {
        fiberSchedulerUnlock(primitiveLock);
        return Result(true);
    }

    WaitNode node;
    scheduler.add(node.counter);
    queueWaiter(node);
    fiberSchedulerUnlock(primitiveLock);

    Result waitResult = scheduler.wait(node.counter);
    fiberSchedulerLock(primitiveLock);
    if (not waitResult and not node.notified)
    {
        SC_FIBERS_ASSERT_RELEASE(removeWaiter(node));
        fiberSchedulerUnlock(primitiveLock);
        SC_FIBERS_TRUST_RESULT(scheduler.done(node.counter));
        return waitResult;
    }
    fiberSchedulerUnlock(primitiveLock);
    return waitResult;
}

Result FiberEvent::signal(FiberScheduler& scheduler)
{
    fiberSchedulerLock(primitiveLock);
    signaled = true;
    while (waitHead != nullptr)
    {
        WaitNode& node = *waitHead;
        waitHead       = node.next;
        node.next      = nullptr;
        node.notified  = true;
        fiberSchedulerUnlock(primitiveLock);
        SC_TRY(scheduler.done(node.counter));
        fiberSchedulerLock(primitiveLock);
    }
    waitTail = nullptr;
    fiberSchedulerUnlock(primitiveLock);
    return Result(true);
}

void FiberEvent::reset()
{
    fiberSchedulerLock(primitiveLock);
    signaled = false;
    fiberSchedulerUnlock(primitiveLock);
}

bool FiberEvent::isSignaled() const
{
    fiberSchedulerLock(primitiveLock);
    const bool result = signaled;
    fiberSchedulerUnlock(primitiveLock);
    return result;
}

void FiberEvent::queueWaiter(WaitNode& node)
{
    node.next = nullptr;
    if (waitTail == nullptr)
    {
        waitHead = &node;
        waitTail = &node;
    }
    else
    {
        waitTail->next = &node;
        waitTail       = &node;
    }
}

bool FiberEvent::removeWaiter(WaitNode& node)
{
    WaitNode* previous = nullptr;
    WaitNode* current  = waitHead;
    while (current != nullptr)
    {
        WaitNode* next = current->next;
        if (current == &node)
        {
            if (previous == nullptr)
            {
                waitHead = next;
            }
            else
            {
                previous->next = next;
            }
            if (waitTail == &node)
            {
                waitTail = previous;
            }
            node.next = nullptr;
            return true;
        }
        previous = current;
        current  = next;
    }
    return false;
}

FiberAutoResetEvent::FiberAutoResetEvent(bool initialSignaled) : signaled(initialSignaled) {}

FiberAutoResetEvent::~FiberAutoResetEvent()
{
    SC_FIBERS_ASSERT_RELEASE(waitHead == nullptr);
    SC_FIBERS_ASSERT_RELEASE(waitTail == nullptr);
}

Result FiberAutoResetEvent::wait(FiberScheduler& scheduler)
{
    if (scheduler.currentTask() == nullptr)
    {
        return Result::Error(FibersResultCategory, FibersError::WrongExecutionContext);
    }
    fiberSchedulerLock(primitiveLock);
    if (signaled)
    {
        signaled = false;
        fiberSchedulerUnlock(primitiveLock);
        return Result(true);
    }

    WaitNode node;
    scheduler.add(node.counter);
    queueWaiter(node);
    fiberSchedulerUnlock(primitiveLock);

    Result waitResult = scheduler.wait(node.counter);
    fiberSchedulerLock(primitiveLock);
    if (not waitResult and not node.notified)
    {
        SC_FIBERS_ASSERT_RELEASE(removeWaiter(node));
        fiberSchedulerUnlock(primitiveLock);
        SC_FIBERS_TRUST_RESULT(scheduler.done(node.counter));
        return waitResult;
    }
    if (not waitResult)
    {
        fiberSchedulerUnlock(primitiveLock);
        SC_TRY(signal(scheduler));
    }
    else
    {
        fiberSchedulerUnlock(primitiveLock);
    }
    return waitResult;
}

Result FiberAutoResetEvent::signal(FiberScheduler& scheduler)
{
    fiberSchedulerLock(primitiveLock);
    WaitNode* node = nullptr;
    if (popWaiter(node))
    {
        node->notified = true;
        fiberSchedulerUnlock(primitiveLock);
        SC_TRY(scheduler.done(node->counter));
        return Result(true);
    }
    signaled = true;
    fiberSchedulerUnlock(primitiveLock);
    return Result(true);
}

void FiberAutoResetEvent::reset()
{
    fiberSchedulerLock(primitiveLock);
    signaled = false;
    fiberSchedulerUnlock(primitiveLock);
}

bool FiberAutoResetEvent::isSignaled() const
{
    fiberSchedulerLock(primitiveLock);
    const bool result = signaled;
    fiberSchedulerUnlock(primitiveLock);
    return result;
}

void FiberAutoResetEvent::queueWaiter(WaitNode& node)
{
    node.next = nullptr;
    if (waitTail == nullptr)
    {
        waitHead = &node;
        waitTail = &node;
    }
    else
    {
        waitTail->next = &node;
        waitTail       = &node;
    }
}

bool FiberAutoResetEvent::popWaiter(WaitNode*& node)
{
    node = waitHead;
    if (node == nullptr)
    {
        return false;
    }
    waitHead   = node->next;
    node->next = nullptr;
    if (waitHead == nullptr)
    {
        waitTail = nullptr;
    }
    return true;
}

bool FiberAutoResetEvent::removeWaiter(WaitNode& node)
{
    WaitNode* previous = nullptr;
    WaitNode* current  = waitHead;
    while (current != nullptr)
    {
        WaitNode* next = current->next;
        if (current == &node)
        {
            if (previous == nullptr)
            {
                waitHead = next;
            }
            else
            {
                previous->next = next;
            }
            if (waitTail == &node)
            {
                waitTail = previous;
            }
            node.next = nullptr;
            return true;
        }
        previous = current;
        current  = next;
    }
    return false;
}

FiberSemaphore::FiberSemaphore(size_t initialCount) : availableCount(initialCount) {}

FiberSemaphore::~FiberSemaphore()
{
    SC_FIBERS_ASSERT_RELEASE(waitHead == nullptr);
    SC_FIBERS_ASSERT_RELEASE(waitTail == nullptr);
}

Result FiberSemaphore::wait(FiberScheduler& scheduler)
{
    if (scheduler.currentTask() == nullptr)
    {
        return Result::Error(FibersResultCategory, FibersError::WrongExecutionContext);
    }
    fiberSchedulerLock(primitiveLock);
    if (availableCount != 0)
    {
        availableCount -= 1;
        fiberSchedulerUnlock(primitiveLock);
        return Result(true);
    }

    WaitNode node;
    scheduler.add(node.counter);
    queueWaiter(node);
    fiberSchedulerUnlock(primitiveLock);

    Result waitResult = scheduler.wait(node.counter);
    fiberSchedulerLock(primitiveLock);
    if (not waitResult and not node.notified)
    {
        SC_FIBERS_ASSERT_RELEASE(removeWaiter(node));
        fiberSchedulerUnlock(primitiveLock);
        SC_FIBERS_TRUST_RESULT(scheduler.done(node.counter));
        return waitResult;
    }
    if (not waitResult)
    {
        fiberSchedulerUnlock(primitiveLock);
        SC_TRY(signal(scheduler, 1));
    }
    else
    {
        fiberSchedulerUnlock(primitiveLock);
    }
    return waitResult;
}

Result FiberSemaphore::signal(FiberScheduler& scheduler, size_t count)
{
    fiberSchedulerLock(primitiveLock);
    for (size_t idx = 0; idx < count; ++idx)
    {
        WaitNode* node = popWaiter();
        if (node == nullptr)
        {
            availableCount += 1;
        }
        else
        {
            node->notified = true;
            fiberSchedulerUnlock(primitiveLock);
            SC_TRY(scheduler.done(node->counter));
            fiberSchedulerLock(primitiveLock);
        }
    }
    fiberSchedulerUnlock(primitiveLock);
    return Result(true);
}

size_t FiberSemaphore::available() const
{
    fiberSchedulerLock(primitiveLock);
    const size_t result = availableCount;
    fiberSchedulerUnlock(primitiveLock);
    return result;
}

void FiberSemaphore::queueWaiter(WaitNode& node)
{
    node.next = nullptr;
    if (waitTail == nullptr)
    {
        waitHead = &node;
        waitTail = &node;
    }
    else
    {
        waitTail->next = &node;
        waitTail       = &node;
    }
}

FiberSemaphore::WaitNode* FiberSemaphore::popWaiter()
{
    WaitNode* node = waitHead;
    if (node == nullptr)
    {
        return nullptr;
    }
    waitHead   = node->next;
    node->next = nullptr;
    if (waitHead == nullptr)
    {
        waitTail = nullptr;
    }
    return node;
}

bool FiberSemaphore::removeWaiter(WaitNode& node)
{
    WaitNode* previous = nullptr;
    WaitNode* current  = waitHead;
    while (current != nullptr)
    {
        WaitNode* next = current->next;
        if (current == &node)
        {
            if (previous == nullptr)
            {
                waitHead = next;
            }
            else
            {
                previous->next = next;
            }
            if (waitTail == &node)
            {
                waitTail = previous;
            }
            node.next = nullptr;
            return true;
        }
        previous = current;
        current  = next;
    }
    return false;
}

FiberMutex::FiberMutex() = default;

FiberMutex::~FiberMutex()
{
    SC_FIBERS_ASSERT_RELEASE(waitHead == nullptr);
    SC_FIBERS_ASSERT_RELEASE(waitTail == nullptr);
}

Result FiberMutex::lock(FiberScheduler& scheduler)
{
    FiberTask* currentTask = scheduler.currentTask();
    if (currentTask == nullptr)
    {
        return Result::Error(FibersResultCategory, FibersError::WrongExecutionContext);
    }
    fiberSchedulerLock(primitiveLock);
    if (not locked)
    {
        locked = true;
        owner  = currentTask;
        fiberSchedulerUnlock(primitiveLock);
        return Result(true);
    }
    if (owner != nullptr and owner == currentTask)
    {
        fiberSchedulerUnlock(primitiveLock);
        SC_FIBERS_ASSERT_RELEASE(false);
        return Result::Error(FibersResultCategory, FibersError::SynchronizationViolation);
    }

    WaitNode node;
    node.task = currentTask;
    scheduler.add(node.counter);
    queueWaiter(node);
    fiberSchedulerUnlock(primitiveLock);

    Result waitResult = scheduler.wait(node.counter);
    fiberSchedulerLock(primitiveLock);
    if (not waitResult and not node.notified)
    {
        SC_FIBERS_ASSERT_RELEASE(removeWaiter(node));
        fiberSchedulerUnlock(primitiveLock);
        SC_FIBERS_TRUST_RESULT(scheduler.done(node.counter));
        return waitResult;
    }
    if (not waitResult)
    {
        fiberSchedulerUnlock(primitiveLock);
        SC_TRY(unlock(scheduler));
    }
    else
    {
        SC_FIBERS_ASSERT_RELEASE(owner == currentTask);
        owner = currentTask;
        fiberSchedulerUnlock(primitiveLock);
    }
    return waitResult;
}

Result FiberMutex::unlock(FiberScheduler& scheduler)
{
    FiberTask* currentTask = scheduler.currentTask();
    if (currentTask == nullptr)
    {
        return Result::Error(FibersResultCategory, FibersError::WrongExecutionContext);
    }
    fiberSchedulerLock(primitiveLock);
    if (not locked)
    {
        fiberSchedulerUnlock(primitiveLock);
        return Result::Error(FibersResultCategory, FibersError::SynchronizationViolation);
    }
    if (owner != currentTask)
    {
        fiberSchedulerUnlock(primitiveLock);
        SC_FIBERS_ASSERT_RELEASE(false);
        return Result::Error(FibersResultCategory, FibersError::WrongOwner);
    }

    WaitNode* node = popWaiter();
    if (node == nullptr)
    {
        locked = false;
        owner  = nullptr;
        fiberSchedulerUnlock(primitiveLock);
    }
    else
    {
        SC_FIBERS_ASSERT_RELEASE(node->task != nullptr);
        owner          = node->task;
        node->notified = true;
        fiberSchedulerUnlock(primitiveLock);
        SC_TRY(scheduler.done(node->counter));
    }
    return Result(true);
}

bool FiberMutex::isLocked() const
{
    fiberSchedulerLock(primitiveLock);
    const bool result = locked;
    fiberSchedulerUnlock(primitiveLock);
    return result;
}

bool FiberMutex::isOwnedByCurrentTask(FiberScheduler& scheduler) const
{
    FiberTask* currentTask = scheduler.currentTask();
    if (currentTask == nullptr)
    {
        return false;
    }
    fiberSchedulerLock(primitiveLock);
    const bool result = owner == currentTask;
    fiberSchedulerUnlock(primitiveLock);
    return result;
}

void FiberMutex::queueWaiter(WaitNode& node)
{
    node.next = nullptr;
    if (waitTail == nullptr)
    {
        waitHead = &node;
        waitTail = &node;
    }
    else
    {
        waitTail->next = &node;
        waitTail       = &node;
    }
}

FiberMutex::WaitNode* FiberMutex::popWaiter()
{
    WaitNode* node = waitHead;
    if (node == nullptr)
    {
        return nullptr;
    }
    waitHead   = node->next;
    node->next = nullptr;
    if (waitHead == nullptr)
    {
        waitTail = nullptr;
    }
    return node;
}

bool FiberMutex::removeWaiter(WaitNode& node)
{
    WaitNode* previous = nullptr;
    WaitNode* current  = waitHead;
    while (current != nullptr)
    {
        WaitNode* next = current->next;
        if (current == &node)
        {
            if (previous == nullptr)
            {
                waitHead = next;
            }
            else
            {
                previous->next = next;
            }
            if (waitTail == &node)
            {
                waitTail = previous;
            }
            node.next = nullptr;
            return true;
        }
        previous = current;
        current  = next;
    }
    return false;
}

FiberScheduler::FiberScheduler() = default;

bool FiberScheduler::supportsRuntimeOwnedStacks() { return FiberContextOperations::supportsRuntimeOwnedStacks(); }

Result FiberScheduler::enableRuntimeOwnedStacks()
{
    if (not FiberContextOperations::supportsRuntimeOwnedStacks())
    {
        return Result::Error(FibersResultCategory, FibersError::OperationUnsupported);
    }
    SC_TRY(checkExecutionThread());
    LockGuard guard(*this, LockCategory::Control);
    if (workerPool != nullptr or hasActiveFibers())
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidState);
    }
#if SC_COMPILER_FILC
    if (runtimeStackThread != nullptr and runtimeStackThread != &fiberContextThreadIdentity)
    {
        return Result::Error(FibersResultCategory, FibersError::WrongExecutionContext);
    }
    runtimeStackThread = &fiberContextThreadIdentity;
#endif
    return Result(true);
}

bool FiberScheduler::usesRuntimeOwnedStacks() const { return runtimeStackThread != nullptr; }

Result FiberScheduler::checkExecutionThread() const
{
#if SC_COMPILER_FILC
    if (runtimeStackThread != nullptr and runtimeStackThread != &fiberContextThreadIdentity)
    {
        return Result::Error(FibersResultCategory, FibersError::WrongExecutionContext);
    }
#endif
    return Result(true);
}

FiberScheduler::~FiberScheduler()
{
    SC_FIBERS_ASSERT_RELEASE(not hasActiveFibers());
    SC_FIBERS_ASSERT_RELEASE(injectionQueue == nullptr);
}

void FiberScheduler::lock(LockCategory category) const
{
    const size_t spinRetries = fiberSchedulerLock(schedulerLock);
    schedulerLockAcquisitions += 1;
    schedulerLockSpinRetries += spinRetries;
    if (spinRetries > 0)
    {
        schedulerLockContentions += 1;
    }
    if (spinRetries > schedulerLockPeakSpinRetries)
    {
        schedulerLockPeakSpinRetries = spinRetries;
    }
    switch (category)
    {
    case LockCategory::Spawn: schedulerLockSpawn += 1; break;
    case LockCategory::Ready: schedulerLockReady += 1; break;
    case LockCategory::Synchronization: schedulerLockSynchronization += 1; break;
    case LockCategory::Completion: schedulerLockCompletion += 1; break;
    case LockCategory::Control: schedulerLockControl += 1; break;
    }
}

void FiberScheduler::unlock() const { fiberSchedulerUnlock(schedulerLock); }

void FiberScheduler::lockInjection() const
{
    const size_t spinRetries = fiberSchedulerLock(injectionLock);
    injectionLockAcquisitions += 1;
    injectionLockSpinRetries += spinRetries;
    if (spinRetries > 0)
    {
        injectionLockContentions += 1;
    }
    if (spinRetries > injectionLockPeakSpinRetries)
    {
        injectionLockPeakSpinRetries = spinRetries;
    }
}

void FiberScheduler::unlockInjection() const { fiberSchedulerUnlock(injectionLock); }

void FiberScheduler::trace(FiberTraceEventType type, FiberTask* task, FiberWorker* worker, size_t value) const
{
    if (traceHooks.callback == nullptr)
    {
        return;
    }

    FiberTraceEvent event;
    event.type      = type;
    event.scheduler = const_cast<FiberScheduler*>(this);
    event.worker    = worker;
    event.task      = task;
    event.value     = value;
    traceHooks.callback(traceHooks.userData, event);
}

Result FiberScheduler::spawn(FiberTask& task, FiberStack& stack, FiberTask::Procedure procedure, FiberCounter* counter)
{
    FiberTaskSpawnOptions options;
    options.counter = counter;
    return spawn(task, stack, procedure, options);
}

Result FiberScheduler::spawn(FiberTask& task, FiberStack& stack, FiberTask::Procedure procedure,
                             FiberCancellationToken token, FiberCounter* counter)
{
    FiberTaskSpawnOptions options;
    options.cancellationToken = token;
    options.counter           = counter;
    return spawn(task, stack, procedure, options);
}

Result FiberScheduler::spawn(FiberTask& task, FiberStack& stack, FiberTask::Procedure procedure,
                             const FiberTaskSpawnOptions& options)
{
    SC_TRY(checkExecutionThread());
    if (stack.isRuntimeOwned() != usesRuntimeOwnedStacks())
    {
        return Result::Error(FibersResultCategory, FibersError::OperationUnsupported);
    }
    if (task.isActive())
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidState);
    }
    if (not procedure.isValid())
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidProcedure);
    }
    FiberTaskStatus previousStatus = FiberTaskStatus::Invalid;
    if (not fiberTaskStatusReserveForSpawn(task.taskStatus, previousStatus))
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidState);
    }

    // Only the producer holding the reservation may read metadata another spawn initializes.
    if (task.originGroup != nullptr)
    {
        fiberTaskStatusStore(task.taskStatus, previousStatus);
        return Result::Error(FibersResultCategory, FibersError::InvalidState);
    }

    FiberWorker* ownerWorker = currentWorkerFor(*this);
    if (ownerWorker != nullptr and canPublishOwnerSpawn(*ownerWorker, options))
    {
        SC_TRY(initializeTaskForSpawn(task, stack, procedure, options));
        fiberAtomicFetchAddSize(activeFibers, 1);
        linkWorkerActiveForSpawn(task, *ownerWorker);
        SC_FIBERS_ASSERT_RELEASE(tryPushWorkerReadyDeque(*ownerWorker, task));
        return Result(true);
    }

    if (canPublishInjectionSpawn(options))
    {
        size_t injectionPosition = 0;
        if (not tryReserveInjection(injectionPosition))
        {
            discardInjectionTombstones();
            if (not tryReserveInjection(injectionPosition))
            {
                fiberTaskStatusStore(task.taskStatus, previousStatus);
                return Result::Error(FibersResultCategory, FibersError::QueueUnavailable);
            }
        }
        fiberAtomicFetchAddSize(injectionPublishing, 1);

        Result initializeResult = initializeTaskForSpawn(task, stack, procedure, options);
        if (not initializeResult)
        {
            publishInjection(injectionPosition, nullptr);
            discardInjectionTombstones();
            const size_t previousPublishing = fiberAtomicFetchSubSize(injectionPublishing, 1);
            SC_FIBERS_ASSERT_RELEASE(previousPublishing > 0);
            if (previousPublishing == 1 and not hasActiveFibers() and workerPool != nullptr)
            {
                workerPool->wakeAllWorkers();
            }
            return initializeResult;
        }

        SC_FIBERS_ASSERT_RELEASE(workerPool != nullptr and not workerPool->workers.empty());
        FiberWorker& registryWorker = workerPool->workers[injectionPosition % workerPool->workers.sizeInElements()];
        fiberAtomicFetchAddSize(activeFibers, 1);
        linkWorkerActiveForSpawn(task, registryWorker);
        fiberAtomicFetchSubSize(injectionPublishing, 1);
        publishInjection(injectionPosition, &task);
        return Result(true);
    }

    LockGuard          guard(*this, LockCategory::Spawn);
    InjectionLockGuard injectionGuard(*this);
    size_t             injectionPosition = 0;
    if (injectionQueue != nullptr and not tryReserveInjection(injectionPosition))
    {
        fiberTaskStatusStore(task.taskStatus, previousStatus);
        return Result::Error(FibersResultCategory, FibersError::QueueUnavailable);
    }

    Result initializeResult = initializeTaskForSpawn(task, stack, procedure, options);
    if (not initializeResult)
    {
        if (injectionQueue != nullptr)
        {
            publishInjection(injectionPosition, nullptr);
            discardInjectionTombstones();
        }
        return initializeResult;
    }
    if (options.counter != nullptr)
    {
        addUnlocked(*options.counter);
    }

    fiberAtomicFetchAddSize(activeFibers, 1);
    fiberTaskStatusStore(task.taskStatus, FiberTaskStatus::Ready);
    linkActiveUnlocked(task);
    if (injectionQueue != nullptr)
    {
        publishInjection(injectionPosition, &task);
    }
    else
    {
        pushReadyUnlocked(task);
    }
    return Result(true);
}

Result FiberScheduler::initializeTaskForSpawn(FiberTask& task, FiberStack& stack, FiberTask::Procedure procedure,
                                              const FiberTaskSpawnOptions& options)
{
    task.procedure            = procedure;
    task.scheduler            = this;
    task.completionCounter    = options.counter;
    task.cancellationToken    = options.cancellationToken;
    task.nextReady            = nullptr;
    task.previousReady        = nullptr;
    task.nextWaiting          = nullptr;
    task.nextActive           = nullptr;
    task.previousActive       = nullptr;
    task.nextGroup            = nullptr;
    task.originGroup          = options.originGroup;
    task.waitingCounter       = nullptr;
    task.suspendCounter       = nullptr;
    task.originPool           = options.originPool;
    task.originTaskClass      = options.originTaskClass;
    task.originStackClass     = options.originStackClass;
    task.originStackMemory    = options.originStackClass != nullptr ? stack.memory() : Span<char>();
    task.activeRegistryWorker = nullptr;
    task.runningWorker        = nullptr;
    task.stackOwner           = nullptr;
    task.taskResult           = Result(true);
    task.suspendAction        = FiberTaskSuspendAction::None;
    fiberTaskCancellationStore(task.cancelRequested, options.cancellationToken.isCancellationRequested());
    task.suspendInterruptible = false;

    Result createResult =
        stack.isRuntimeOwned()
            ? FiberContextOperations::createRuntimeOwned(task.context(), stack.sizeInBytes(), taskEntry, &task)
            : FiberContextOperations::create(task.context(), stack.memory(), taskEntry, &task,
                                             stack.nativeStackMapping);
    if (not createResult)
    {
        task.procedure            = FiberTask::Procedure();
        task.scheduler            = nullptr;
        task.completionCounter    = nullptr;
        task.cancellationToken    = FiberCancellationToken();
        task.nextReady            = nullptr;
        task.previousReady        = nullptr;
        task.nextWaiting          = nullptr;
        task.nextActive           = nullptr;
        task.previousActive       = nullptr;
        task.nextGroup            = nullptr;
        task.originGroup          = nullptr;
        task.waitingCounter       = nullptr;
        task.suspendCounter       = nullptr;
        task.originPool           = nullptr;
        task.originTaskClass      = nullptr;
        task.originStackClass     = nullptr;
        task.originStackMemory    = {};
        task.activeRegistryWorker = nullptr;
        task.runningWorker        = nullptr;
        task.stackOwner           = nullptr;
        task.suspendAction        = FiberTaskSuspendAction::None;
        fiberTaskCancellationStore(task.cancelRequested, false);
        task.suspendInterruptible = false;
        // A retry can acquire the record as soon as Invalid is visible.
        fiberTaskStatusStore(task.taskStatus, FiberTaskStatus::Invalid);
        return createResult;
    }

    if (stack.stackOwner != nullptr)
    {
        static_cast<FiberVirtualStackInternal*>(stack.stackOwner)->acquireStack();
        task.stackOwner = stack.stackOwner;
    }
    if (options.setUserData)
    {
        task.taskUserData = options.userData;
    }
    if (task.originGroup != nullptr)
    {
        task.originGroup->linkTask(task);
    }
    return Result(true);
}

bool FiberScheduler::canPublishOwnerSpawn(FiberWorker& worker, const FiberTaskSpawnOptions& options) const
{
    if (options.counter != nullptr or workerPool == nullptr or worker.localDeque == nullptr or
        not worker.localSchedulingActive or worker.localQueueScheduler != this)
    {
        return false;
    }

    bool belongsToPool = false;
    for (FiberWorker& poolWorker : workerPool->workers)
    {
        if (&poolWorker == &worker)
        {
            belongsToPool = true;
            break;
        }
    }
    if (not belongsToPool)
    {
        return false;
    }

    const size_t top    = fiberAtomicLoadSize(worker.localDequeTop);
    const size_t bottom = fiberAtomicLoadSize(worker.localDequeBottom);
    return bottom >= top and bottom - top < worker.localDequeCapacity;
}

bool FiberScheduler::canPublishInjectionSpawn(const FiberTaskSpawnOptions& options) const
{
    return injectionQueue != nullptr and workerPool != nullptr and options.counter == nullptr and
           options.originGroup == nullptr;
}

void FiberScheduler::linkWorkerActiveForSpawn(FiberTask& task, FiberWorker& worker)
{
    fiberSchedulerLock(worker.activeRegistryLock);
    task.nextActive           = worker.activeHead;
    task.previousActive       = nullptr;
    task.activeRegistryWorker = &worker;
    if (worker.activeHead != nullptr)
    {
        worker.activeHead->previousActive = &task;
    }
    worker.activeHead = &task;
    fiberTaskStatusStore(task.taskStatus, FiberTaskStatus::Ready);
    fiberSchedulerUnlock(worker.activeRegistryLock);
}

Result FiberScheduler::runOnce()
{
    FiberWorker worker;
    return runOnce(worker);
}

Result FiberScheduler::runOnce(FiberWorker& worker)
{
    SC_TRY(checkExecutionThread());
    FiberTask* task = nullptr;
    {
        LockGuard guard(*this, LockCategory::Ready);
        fiberAtomicFetchAddSize(worker.runAttempts, 1);
        task = popReadyUnlocked();
        if (task == nullptr)
        {
            fiberAtomicFetchAddSize(worker.idlePolls, 1);
            return fiberAtomicLoadSize(activeFibers) == 0
                       ? Result(true)
                       : Result::Error(FibersResultCategory, FibersError::NoProgress);
        }
        SC_FIBERS_ASSERT_RELEASE(
            fiberTaskStatusCompareExchange(task->taskStatus, FiberTaskStatus::Ready, FiberTaskStatus::Running));
        moveActiveToWorkerUnlocked(*task, worker);
    }
    return runReadyTask(*task, worker);
}

Result FiberScheduler::runOnce(FiberWorker& worker, Span<FiberWorker> workerGroup)
{
    SC_TRY(checkExecutionThread());
    if (usesRuntimeOwnedStacks() and not workerGroup.empty())
    {
        return Result::Error(FibersResultCategory, FibersError::OperationUnsupported);
    }
    FiberTask* task = nullptr;
    {
        LockGuard guard(*this, LockCategory::Ready);
        for (size_t workerIndex = 0; workerIndex < workerGroup.sizeInElements(); ++workerIndex)
        {
            FiberWorker& groupWorker = workerGroup[workerIndex];
            SC_FIBERS_ASSERT_RELEASE(groupWorker.localQueueScheduler == nullptr or
                                     groupWorker.localQueueScheduler == this);
            groupWorker.localSchedulingActive = true;
            groupWorker.localQueueScheduler   = this;
            if (not groupWorker.stealCursorInitialized)
            {
                groupWorker.stealCursor            = (workerIndex + 1) % workerGroup.sizeInElements();
                groupWorker.stealCursorInitialized = true;
            }
        }
        fiberAtomicFetchAddSize(worker.runAttempts, 1);
        task = popReadyUnlocked(worker, workerGroup);
        if (task == nullptr)
        {
            fiberAtomicFetchAddSize(worker.idlePolls, 1);
            return fiberAtomicLoadSize(activeFibers) == 0
                       ? Result(true)
                       : Result::Error(FibersResultCategory, FibersError::NoProgress);
        }
        SC_FIBERS_ASSERT_RELEASE(
            fiberTaskStatusCompareExchange(task->taskStatus, FiberTaskStatus::Ready, FiberTaskStatus::Running));
        moveActiveToWorkerUnlocked(*task, worker);
    }
    return runReadyTask(*task, worker);
}

Result FiberScheduler::runNoWait()
{
    FiberWorker worker;
    return runNoWait(worker);
}

Result FiberScheduler::runNoWait(FiberWorker& worker) { return runNoWait(worker, {}); }

Result FiberScheduler::runNoWait(FiberWorker& worker, Span<FiberWorker> stealWorkers)
{
    SC_TRY(checkExecutionThread());
    if (usesRuntimeOwnedStacks() and not stealWorkers.empty())
    {
        return Result::Error(FibersResultCategory, FibersError::OperationUnsupported);
    }
    FiberTask* task                 = nullptr;
    const bool configuredDequeOwner = workerPool != nullptr and workerPool->workers.data() == stealWorkers.data() and
                                      workerPool->workers.sizeInElements() == stealWorkers.sizeInElements() and
                                      worker.localDeque != nullptr and worker.localSchedulingActive and
                                      worker.localQueueScheduler == this;
    if (not configuredDequeOwner)
    {
        LockGuard guard(*this, LockCategory::Ready);
        for (size_t workerIndex = 0; workerIndex < stealWorkers.sizeInElements(); ++workerIndex)
        {
            FiberWorker& groupWorker = stealWorkers[workerIndex];
            SC_FIBERS_ASSERT_RELEASE(groupWorker.localQueueScheduler == nullptr or
                                     groupWorker.localQueueScheduler == this);
            groupWorker.localSchedulingActive = true;
            groupWorker.localQueueScheduler   = this;
            if (not groupWorker.stealCursorInitialized)
            {
                groupWorker.stealCursor            = (workerIndex + 1) % stealWorkers.sizeInElements();
                groupWorker.stealCursorInitialized = true;
            }
        }
    }
    fiberAtomicFetchAddSize(worker.runAttempts, 1);

    if (worker.localDeque != nullptr and worker.localQueueScheduler == this)
    {
        task = popWorkerReadyUnlocked(worker);
    }

    if (task != nullptr)
    {
        SC_FIBERS_ASSERT_RELEASE(
            fiberTaskStatusCompareExchange(task->taskStatus, FiberTaskStatus::Ready, FiberTaskStatus::Running));
        if (task->activeRegistryWorker == nullptr)
        {
            LockGuard guard(*this, LockCategory::Ready);
            moveActiveToWorkerUnlocked(*task, worker);
        }
    }
    else if (configuredDequeOwner)
    {
        if (fiberAtomicLoadSize(readyFibers) != 0)
        {
            task = stealReadyUnlocked(worker, stealWorkers);
        }
        if (task != nullptr)
        {
            SC_FIBERS_ASSERT_RELEASE(
                fiberTaskStatusCompareExchange(task->taskStatus, FiberTaskStatus::Ready, FiberTaskStatus::Running));
        }
    }

    if (task == nullptr and configuredDequeOwner and fiberAtomicLoadSize(injectionReady) != 0)
    {
        task = popInjectionBatch(worker);
        if (task != nullptr)
        {
            SC_FIBERS_ASSERT_RELEASE(
                fiberTaskStatusCompareExchange(task->taskStatus, FiberTaskStatus::Ready, FiberTaskStatus::Running));
        }
    }

    if (task == nullptr and configuredDequeOwner and fiberAtomicLoadSize(globalReadyFibers) == 0)
    {
        fiberAtomicFetchAddSize(worker.idlePolls, 1);
        return Result(true);
    }

    if (task == nullptr)
    {
        LockGuard guard(*this, LockCategory::Ready);
        if (worker.localDeque != nullptr)
        {
            task = configuredDequeOwner ? popReadyBatchUnlocked(worker) : popReadyUnlocked();
        }
        else
        {
            task = popReadyUnlocked(worker, stealWorkers);
        }
        if (task == nullptr and worker.localDeque != nullptr)
        {
            if (fiberAtomicLoadSize(readyFibers) != 0)
            {
                task = stealReadyUnlocked(worker, stealWorkers);
            }
        }
        if (task == nullptr and worker.localDeque != nullptr)
        {
            task = popWorkerReadyUnlocked(worker);
        }
        if (task == nullptr)
        {
            fiberAtomicFetchAddSize(worker.idlePolls, 1);
            if (stealWorkers.sizeInElements() == 0 and fiberAtomicLoadSize(readyFibers) != 0)
            {
                return Result::Error(FibersResultCategory, FibersError::UnexpectedWorkerState);
            }
            return Result(true);
        }
        SC_FIBERS_ASSERT_RELEASE(
            fiberTaskStatusCompareExchange(task->taskStatus, FiberTaskStatus::Ready, FiberTaskStatus::Running));
        moveActiveToWorkerUnlocked(*task, worker);
    }
    return runReadyTask(*task, worker);
}

Result FiberScheduler::runReadyFibers()
{
    FiberWorker worker;
    return runReadyFibers(worker);
}

Result FiberScheduler::runReadyFibers(FiberWorker& worker)
{
    SC_TRY(checkExecutionThread());
    while (hasReadyFibers())
    {
        SC_TRY(runNoWait(worker));
    }
    return Result(true);
}

Result FiberScheduler::runReadyFibers(FiberWorker& worker, Span<FiberWorker> workerGroup)
{
    SC_TRY(checkExecutionThread());
    if (usesRuntimeOwnedStacks() and not workerGroup.empty())
    {
        return Result::Error(FibersResultCategory, FibersError::OperationUnsupported);
    }
    while (hasReadyFibers())
    {
        SC_TRY(runNoWait(worker, workerGroup));
    }
    return Result(true);
}

Result FiberScheduler::run()
{
    FiberWorker worker;
    return run(worker);
}

Result FiberScheduler::run(FiberWorker& worker)
{
    SC_TRY(checkExecutionThread());
    while (hasActiveFibers())
    {
        SC_TRY(runOnce(worker));
    }
    return Result(true);
}

Result FiberScheduler::run(FiberWorker& worker, Span<FiberWorker> workerGroup)
{
    SC_TRY(checkExecutionThread());
    if (usesRuntimeOwnedStacks() and not workerGroup.empty())
    {
        return Result::Error(FibersResultCategory, FibersError::OperationUnsupported);
    }
    while (hasActiveFibers())
    {
        SC_TRY(runOnce(worker, workerGroup));
    }
    return Result(true);
}

Result FiberScheduler::createWorkerDeques(FiberAllocator& allocator, Span<FiberWorker> workers,
                                          size_t capacityPerWorker)
{
    if (usesRuntimeOwnedStacks())
    {
        return Result::Error(FibersResultCategory, FibersError::OperationUnsupported);
    }
    if (not allocator.isOpen())
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidState);
    }
    if (capacityPerWorker == 0)
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidConfiguration);
    }

    size_t allocatedWorkers = 0;
    for (FiberWorker& worker : workers)
    {
        if (worker.localDeque != nullptr)
        {
            releaseWorkerDeques({workers.data(), allocatedWorkers});
            return Result::Error(FibersResultCategory, FibersError::InvalidState);
        }
        if (worker.localReadyFibers != 0)
        {
            releaseWorkerDeques({workers.data(), allocatedWorkers});
            return Result::Error(FibersResultCategory, FibersError::InvalidState);
        }

        const size_t dequeBytes = capacityPerWorker * sizeof(FiberTask*);
        void*        memory     = allocator.allocate(&worker, dequeBytes, alignof(FiberTask*));
        if (memory == nullptr)
        {
            releaseWorkerDeques({workers.data(), allocatedWorkers});
            return Result::Error(FibersResultCategory, FibersError::AllocationFailed);
        }

        worker.localDeque          = static_cast<FiberTask**>(memory);
        worker.localDequeAllocator = &allocator;
        worker.localDequeCapacity  = capacityPerWorker;
        worker.localDequeHead      = 0;
        fiberAtomicStoreSize(worker.localDequeTop, 0);
        fiberAtomicStoreSize(worker.localDequeBottom, 0);
        worker.localReadyFibers = 0;
        for (size_t idx = 0; idx < capacityPerWorker; ++idx)
        {
            worker.localDeque[idx] = nullptr;
        }
        allocatedWorkers++;
    }
    return Result(true);
}

Result FiberScheduler::createInjectionQueue(FiberAllocator& allocator, size_t capacity)
{
    static_assert(sizeof(InjectionSlot) == FiberInjectionSlotStorageSize, "Update FiberInjectionSlotStorageSize");
    if (not allocator.isOpen())
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidState);
    }
    if (capacity == 0)
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidConfiguration);
    }
    if (injectionQueue != nullptr)
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidState);
    }

    void* memory = allocator.allocate(this, capacity * sizeof(InjectionSlot), alignof(InjectionSlot));
    if (memory == nullptr)
    {
        return Result::Error(FibersResultCategory, FibersError::AllocationFailed);
    }

    injectionQueue          = static_cast<InjectionSlot*>(memory);
    injectionAllocator      = &allocator;
    injectionCapacity       = capacity;
    injectionHead           = 0;
    injectionTail           = 0;
    injectionReady          = 0;
    injectionPublishing     = 0;
    injectionPeak           = 0;
    injectionSpills         = 0;
    injectionClaimBatchPeak = 0;
    for (size_t index = 0; index < capacity; ++index)
    {
        injectionQueue[index].task = nullptr;
        fiberAtomicStoreSize(injectionQueue[index].sequence, index);
    }
    return Result(true);
}

void FiberScheduler::releaseInjectionQueue()
{
    SC_FIBERS_ASSERT_RELEASE(fiberAtomicLoadSize(injectionReady) == 0);
    SC_FIBERS_ASSERT_RELEASE(fiberAtomicLoadSize(injectionPublishing) == 0);
    SC_FIBERS_ASSERT_RELEASE(fiberAtomicLoadSize(injectionHead) == fiberAtomicLoadSize(injectionTail));
    if (injectionQueue != nullptr and injectionAllocator != nullptr)
    {
        injectionAllocator->release(injectionQueue);
    }
    injectionQueue      = nullptr;
    injectionAllocator  = nullptr;
    injectionCapacity   = 0;
    injectionHead       = 0;
    injectionTail       = 0;
    injectionReady      = 0;
    injectionPublishing = 0;
}

void FiberScheduler::releaseWorkerDeques(Span<FiberWorker> workers)
{
    for (FiberWorker& worker : workers)
    {
        SC_FIBERS_ASSERT_RELEASE(worker.localReadyFibers == 0);
        SC_FIBERS_ASSERT_RELEASE(worker.localReadyHead == nullptr);
        SC_FIBERS_ASSERT_RELEASE(worker.localReadyTail == nullptr);
        if (worker.localDeque != nullptr and worker.localDequeAllocator != nullptr)
        {
            worker.localDequeAllocator->release(worker.localDeque);
        }
        worker.localDeque          = nullptr;
        worker.localDequeAllocator = nullptr;
        worker.localDequeCapacity  = 0;
        worker.localDequeHead      = 0;
        fiberAtomicStoreSize(worker.localDequeTop, 0);
        fiberAtomicStoreSize(worker.localDequeBottom, 0);
        worker.localReadyFibers = 0;
    }
}

Result FiberScheduler::yield()
{
    FiberWorker* worker = currentWorkerFor(*this);
    if (worker == nullptr or worker->workerTask == nullptr)
    {
        return Result::Error(FibersResultCategory, FibersError::WrongExecutionContext);
    }

    FiberTask& task = *worker->workerTask;
    if (task.isCancellationRequested())
    {
        return Result::Error(FibersResultCategory, FibersError::Cancelled);
    }

    task.suspendAction        = FiberTaskSuspendAction::Ready;
    task.suspendCounter       = nullptr;
    task.suspendInterruptible = false;
    task.preferredWorker      = worker->localSchedulingActive ? worker : nullptr;
    task.runningWorker        = nullptr;
    fiberAtomicFetchAddSize(worker->yieldedFibers, 1);
    worker->workerTask = nullptr;

    trace(FiberTraceEventType::TaskYielded, &task, worker);
    FiberContextOperations::switchTo(task.context(), worker->rootContext());
    return task.isCancellationRequested() ? Result::Error(FibersResultCategory, FibersError::Cancelled) : Result(true);
}

Result FiberScheduler::shutdown()
{
    SC_TRY(checkExecutionThread());
    SC_TRY(requestCancelAll());
    return run();
}

Result FiberScheduler::shutdown(FiberWorker& worker)
{
    SC_TRY(checkExecutionThread());
    SC_TRY(requestCancelAll());
    return run(worker);
}

Result FiberScheduler::shutdown(FiberWorker& worker, Span<FiberWorker> workerGroup)
{
    SC_TRY(checkExecutionThread());
    if (usesRuntimeOwnedStacks() and not workerGroup.empty())
    {
        return Result::Error(FibersResultCategory, FibersError::OperationUnsupported);
    }
    SC_TRY(requestCancelAll());
    return run(worker, workerGroup);
}

Result FiberScheduler::requestCancel(FiberTask& task)
{
    LockGuard guard(*this);

    if (not task.isActive())
    {
        return Result(true);
    }
    if (task.scheduler != this)
    {
        return Result::Error(FibersResultCategory, FibersError::WrongScheduler);
    }

    return cancelTaskUnlocked(task);
}

Result FiberScheduler::requestCancel(FiberCancellationTokenSource& tokenSource)
{
    tokenSource.requestCancel();

    LockGuard guard(*this);
    {
        InjectionLockGuard injectionGuard(*this);
        FiberTask*         task = activeHead;
        while (task != nullptr)
        {
            FiberTask* next = task->nextActive;
            if (task->cancellationToken.source == &tokenSource)
            {
                SC_TRY(cancelTaskUnlocked(*task));
            }
            task = next;
        }
    }
    if (workerPool != nullptr)
    {
        for (FiberWorker& worker : workerPool->workers)
        {
            cancelWorkerActiveUnlocked(worker, &tokenSource);
        }
    }
    return Result(true);
}

Result FiberScheduler::requestCancelAll()
{
    LockGuard guard(*this);
    {
        InjectionLockGuard injectionGuard(*this);
        FiberTask*         task = activeHead;
        while (task != nullptr)
        {
            FiberTask* next = task->nextActive;
            SC_TRY(cancelTaskUnlocked(*task));
            task = next;
        }
    }
    if (workerPool != nullptr)
    {
        for (FiberWorker& worker : workerPool->workers)
        {
            cancelWorkerActiveUnlocked(worker, nullptr);
        }
    }
    return Result(true);
}

void FiberScheduler::add(FiberCounter& counter)
{
    LockGuard guard(*this, LockCategory::Synchronization);
    addUnlocked(counter);
}

Result FiberScheduler::done(FiberCounter& counter)
{
    size_t value = fiberAtomicLoadSize(counter.counterValue);
    while (value > 1)
    {
        if (fiberAtomicCompareExchangeSize(counter.counterValue, value, value - 1))
        {
            return Result(true);
        }
    }
    if (value == 0)
    {
        return Result::Error(FibersResultCategory, FibersError::CounterUnderflow);
    }

    // Serialize the final transition with add() and waiter publication so generations cannot overlap.
    LockGuard guard(*this, LockCategory::Synchronization);
    return doneUnlocked(counter);
}

void FiberScheduler::addUnlocked(FiberCounter& counter) { fiberAtomicFetchAddSize(counter.counterValue, 1); }

Result FiberScheduler::doneUnlocked(FiberCounter& counter)
{
    size_t value = fiberAtomicLoadSize(counter.counterValue);
    while (value != 0)
    {
        if (fiberAtomicCompareExchangeSize(counter.counterValue, value, value - 1))
        {
            if (value == 1)
            {
                wakeCounterWaitersUnlocked(counter);
            }
            return Result(true);
        }
    }
    return Result::Error(FibersResultCategory, FibersError::CounterUnderflow);
}

Result FiberScheduler::wait(FiberCounter& counter) { return waitImpl(counter, true); }

Result FiberScheduler::waitUninterruptible(FiberCounter& counter) { return waitImpl(counter, false); }

void FiberScheduler::setTraceHooks(const FiberTraceHooks& hooks)
{
    LockGuard guard(*this);
    traceHooks = hooks;
}

void FiberScheduler::clearTraceHooks()
{
    LockGuard guard(*this);
    traceHooks = {};
}

Result FiberScheduler::waitImpl(FiberCounter& counter, bool interruptible)
{
    {
        LockGuard guard(*this, LockCategory::Synchronization);
        if (fiberAtomicLoadSize(counter.counterValue) == 0)
        {
            return Result(true);
        }
    }

    FiberWorker* worker = currentWorkerFor(*this);
    if (worker == nullptr or worker->workerTask == nullptr)
    {
        while (true)
        {
            {
                LockGuard guard(*this, LockCategory::Synchronization);
                if (fiberAtomicLoadSize(counter.counterValue) == 0)
                {
                    return Result(true);
                }
            }
            SC_TRY(runOnce());
        }
    }

    FiberTask& task = *worker->workerTask;
    if (interruptible and task.isCancellationRequested())
    {
        return Result::Error(FibersResultCategory, FibersError::Cancelled);
    }

    task.suspendAction        = FiberTaskSuspendAction::CounterWait;
    task.suspendCounter       = &counter;
    task.suspendInterruptible = interruptible;
    task.preferredWorker      = worker->localSchedulingActive ? worker : nullptr;
    SC_FIBERS_ASSERT_RELEASE(fiberTaskStatusCompareExchangeSuspending(task.taskStatus));
    task.runningWorker = nullptr;
    worker->waitingFibers += 1;
    worker->workerTask = nullptr;

    trace(FiberTraceEventType::TaskWaiting, &task, worker);
    FiberContextOperations::switchTo(task.context(), worker->rootContext());
    return interruptible and task.isCancellationRequested()
               ? Result::Error(FibersResultCategory, FibersError::Cancelled)
               : Result(true);
}

FiberTask* FiberScheduler::currentTask()
{
    FiberWorker* worker = currentWorkerFor(*this);
    return worker == nullptr ? nullptr : worker->workerTask;
}

const FiberTask* FiberScheduler::currentTask() const
{
    const FiberWorker* worker = currentWorkerFor(*this);
    return worker == nullptr ? nullptr : worker->workerTask;
}

bool FiberScheduler::isCurrentTaskCancellationRequested() const
{
    const FiberWorker* worker = currentWorkerFor(*this);
    if (worker == nullptr or worker->workerTask == nullptr)
    {
        return false;
    }
    return worker->workerTask->isCancellationRequested();
}

bool FiberScheduler::hasReadyFibers() const { return fiberAtomicLoadSize(readyFibers) != 0; }

bool FiberScheduler::hasActiveFibers() const { return fiberAtomicLoadSize(activeFibers) != 0; }

size_t FiberScheduler::readyFiberCount() const { return fiberAtomicLoadSize(readyFibers); }

size_t FiberScheduler::readyFiberCount(const FiberWorker& worker) const
{
    LockGuard guard(*this);
    if (worker.localQueueScheduler != this)
    {
        return 0;
    }
    if (worker.localDeque != nullptr)
    {
        const size_t top    = fiberAtomicLoadSize(worker.localDequeTop);
        const size_t bottom = fiberAtomicLoadSize(worker.localDequeBottom);
        return bottom >= top ? bottom - top : 0;
    }
    return worker.localReadyFibers;
}

size_t FiberScheduler::stolenFiberCount(const FiberWorker& worker) const
{
    LockGuard guard(*this);
    return worker.stolenFibers;
}

size_t FiberScheduler::stolenFiberCount(Span<FiberWorker> workers) const
{
    LockGuard guard(*this);
    size_t    stolen = 0;
    for (const FiberWorker& worker : workers)
    {
        stolen += worker.stolenFibers;
    }
    return stolen;
}

size_t FiberScheduler::activeFiberCount() const { return fiberAtomicLoadSize(activeFibers); }

void FiberScheduler::schedulerDiagnostics(FiberSchedulerDiagnostics& diagnostics) const
{
    LockGuard          guard(*this);
    InjectionLockGuard injectionGuard(*this);

    diagnostics.readyFibers                  = fiberAtomicLoadSize(readyFibers);
    diagnostics.globalReadyFibers            = fiberAtomicLoadSize(globalReadyFibers);
    diagnostics.activeFibers                 = fiberAtomicLoadSize(activeFibers);
    diagnostics.injectionCapacity            = injectionCapacity;
    diagnostics.injectionReady               = fiberAtomicLoadSize(injectionReady);
    diagnostics.injectionPublishing          = fiberAtomicLoadSize(injectionPublishing);
    diagnostics.injectionPeak                = fiberAtomicLoadSize(injectionPeak);
    diagnostics.injectionSpills              = injectionSpills;
    diagnostics.injectionClaimBatchPeak      = fiberAtomicLoadSize(injectionClaimBatchPeak);
    diagnostics.injectionLockAcquisitions    = injectionLockAcquisitions;
    diagnostics.injectionLockContentions     = injectionLockContentions;
    diagnostics.injectionLockSpinRetries     = injectionLockSpinRetries;
    diagnostics.injectionLockPeakSpinRetries = injectionLockPeakSpinRetries;
    diagnostics.lockAcquisitions             = schedulerLockAcquisitions;
    diagnostics.lockContentions              = schedulerLockContentions;
    diagnostics.lockSpinRetries              = schedulerLockSpinRetries;
    diagnostics.lockPeakSpinRetries          = schedulerLockPeakSpinRetries;
    diagnostics.lockSpawn                    = schedulerLockSpawn;
    diagnostics.lockReady                    = schedulerLockReady;
    diagnostics.lockSynchronization          = schedulerLockSynchronization;
    diagnostics.lockCompletion               = schedulerLockCompletion;
    diagnostics.lockControl                  = schedulerLockControl;
}

void FiberScheduler::resetSchedulerDiagnostics()
{
    LockGuard          guard(*this);
    InjectionLockGuard injectionGuard(*this);

    schedulerLockAcquisitions    = 0;
    schedulerLockContentions     = 0;
    schedulerLockSpinRetries     = 0;
    schedulerLockPeakSpinRetries = 0;
    schedulerLockSpawn           = 0;
    schedulerLockReady           = 0;
    schedulerLockSynchronization = 0;
    schedulerLockCompletion      = 0;
    schedulerLockControl         = 0;
    fiberAtomicStoreSize(injectionPeak, fiberAtomicLoadSize(injectionReady));
    injectionSpills = 0;

    fiberAtomicStoreSize(injectionClaimBatchPeak, 0);
    injectionLockAcquisitions    = 0;
    injectionLockContentions     = 0;
    injectionLockSpinRetries     = 0;
    injectionLockPeakSpinRetries = 0;
}

void FiberScheduler::workerDiagnostics(const FiberWorker& worker, FiberWorkerDiagnostics& diagnostics) const
{
    LockGuard guard(*this);

    size_t readyFibersForWorker = 0;
    if (worker.localQueueScheduler == this)
    {
        if (worker.localDeque != nullptr)
        {
            const size_t top     = fiberAtomicLoadSize(worker.localDequeTop);
            const size_t bottom  = fiberAtomicLoadSize(worker.localDequeBottom);
            readyFibersForWorker = bottom >= top ? bottom - top : 0;
        }
        else
        {
            readyFibersForWorker = worker.localReadyFibers;
        }
    }

    diagnostics.readyFibers        = readyFibersForWorker;
    diagnostics.readyPeakFibers    = worker.localReadyPeakFibers;
    diagnostics.dequeCapacity      = worker.localDequeCapacity;
    diagnostics.spilledFibers      = worker.localSpilledFibers;
    diagnostics.stealAttempts      = worker.stealAttempts;
    diagnostics.stealVictimProbes  = worker.stealVictimProbes;
    diagnostics.stolenFibers       = worker.stolenFibers;
    diagnostics.stolenBatches      = worker.stolenBatches;
    diagnostics.stolenBatchPeak    = worker.stolenBatchPeak;
    diagnostics.failedSteals       = worker.failedSteals;
    diagnostics.runAttempts        = fiberAtomicLoadSize(worker.runAttempts);
    diagnostics.idlePolls          = fiberAtomicLoadSize(worker.idlePolls);
    diagnostics.idleSpinIterations = fiberAtomicLoadSize(worker.idleSpinIterations);
    diagnostics.parkAttempts       = fiberAtomicLoadSize(worker.parkAttempts);
    diagnostics.parkedWakeups      = fiberAtomicLoadSize(worker.parkedWakeups);
    diagnostics.executedFibers     = fiberAtomicLoadSize(worker.executedFibers);
    diagnostics.completedFibers    = worker.completedFibers;
    diagnostics.yieldedFibers      = fiberAtomicLoadSize(worker.yieldedFibers);
    diagnostics.waitingFibers      = worker.waitingFibers;
}

void FiberScheduler::workerDiagnostics(Span<FiberWorker> workers, FiberWorkerDiagnostics& diagnostics) const
{
    LockGuard guard(*this);

    diagnostics = {};
    for (const FiberWorker& worker : workers)
    {
        size_t readyFibersForWorker = 0;
        if (worker.localQueueScheduler == this)
        {
            if (worker.localDeque != nullptr)
            {
                const size_t top     = fiberAtomicLoadSize(worker.localDequeTop);
                const size_t bottom  = fiberAtomicLoadSize(worker.localDequeBottom);
                readyFibersForWorker = bottom >= top ? bottom - top : 0;
            }
            else
            {
                readyFibersForWorker = worker.localReadyFibers;
            }
        }
        diagnostics.readyFibers += readyFibersForWorker;
        diagnostics.readyPeakFibers += worker.localReadyPeakFibers;
        diagnostics.dequeCapacity += worker.localDequeCapacity;
        diagnostics.spilledFibers += worker.localSpilledFibers;
        diagnostics.stealAttempts += worker.stealAttempts;
        diagnostics.stealVictimProbes += worker.stealVictimProbes;
        diagnostics.stolenFibers += worker.stolenFibers;
        diagnostics.stolenBatches += worker.stolenBatches;
        if (worker.stolenBatchPeak > diagnostics.stolenBatchPeak)
        {
            diagnostics.stolenBatchPeak = worker.stolenBatchPeak;
        }
        diagnostics.failedSteals += worker.failedSteals;
        diagnostics.runAttempts += fiberAtomicLoadSize(worker.runAttempts);
        diagnostics.idlePolls += fiberAtomicLoadSize(worker.idlePolls);
        diagnostics.idleSpinIterations += fiberAtomicLoadSize(worker.idleSpinIterations);
        diagnostics.parkAttempts += fiberAtomicLoadSize(worker.parkAttempts);
        diagnostics.parkedWakeups += fiberAtomicLoadSize(worker.parkedWakeups);
        diagnostics.executedFibers += fiberAtomicLoadSize(worker.executedFibers);
        diagnostics.completedFibers += worker.completedFibers;
        diagnostics.yieldedFibers += fiberAtomicLoadSize(worker.yieldedFibers);
        diagnostics.waitingFibers += worker.waitingFibers;
    }
}

void FiberScheduler::resetWorkerDiagnostics(FiberWorker& worker)
{
    LockGuard guard(*this);
    if (worker.localDeque != nullptr)
    {
        const size_t top            = fiberAtomicLoadSize(worker.localDequeTop);
        const size_t bottom         = fiberAtomicLoadSize(worker.localDequeBottom);
        worker.localReadyPeakFibers = bottom >= top ? bottom - top : 0;
    }
    else
    {
        worker.localReadyPeakFibers = worker.localReadyFibers;
    }
    worker.localSpilledFibers = 0;
    worker.stealAttempts      = 0;
    worker.stealVictimProbes  = 0;
    worker.stolenFibers       = 0;
    worker.stolenBatches      = 0;
    worker.stolenBatchPeak    = 0;
    worker.failedSteals       = 0;
    fiberAtomicStoreSize(worker.runAttempts, 0);
    fiberAtomicStoreSize(worker.idlePolls, 0);
    fiberAtomicStoreSize(worker.idleSpinIterations, 0);
    fiberAtomicStoreSize(worker.parkAttempts, 0);
    fiberAtomicStoreSize(worker.parkedWakeups, 0);
    fiberAtomicStoreSize(worker.executedFibers, 0);
    worker.completedFibers = 0;
    fiberAtomicStoreSize(worker.yieldedFibers, 0);
    worker.waitingFibers = 0;
}

void FiberScheduler::resetWorkerDiagnostics(Span<FiberWorker> workers)
{
    LockGuard guard(*this);
    for (FiberWorker& worker : workers)
    {
        if (worker.localDeque != nullptr)
        {
            const size_t top            = fiberAtomicLoadSize(worker.localDequeTop);
            const size_t bottom         = fiberAtomicLoadSize(worker.localDequeBottom);
            worker.localReadyPeakFibers = bottom >= top ? bottom - top : 0;
        }
        else
        {
            worker.localReadyPeakFibers = worker.localReadyFibers;
        }
        worker.localSpilledFibers = 0;
        worker.stealAttempts      = 0;
        worker.stealVictimProbes  = 0;
        worker.stolenFibers       = 0;
        worker.stolenBatches      = 0;
        worker.stolenBatchPeak    = 0;
        worker.failedSteals       = 0;
        fiberAtomicStoreSize(worker.runAttempts, 0);
        fiberAtomicStoreSize(worker.idlePolls, 0);
        fiberAtomicStoreSize(worker.idleSpinIterations, 0);
        fiberAtomicStoreSize(worker.parkAttempts, 0);
        fiberAtomicStoreSize(worker.parkedWakeups, 0);
        fiberAtomicStoreSize(worker.executedFibers, 0);
        worker.completedFibers = 0;
        fiberAtomicStoreSize(worker.yieldedFibers, 0);
        worker.waitingFibers = 0;
    }
}

void FiberScheduler::notifyReadyWorkUnlocked()
{
    if (workerPool != nullptr)
    {
        workerPool->wakeOneWorker();
    }
}

bool FiberScheduler::tryPushInjectionUnlocked(FiberTask& task)
{
    size_t position = 0;
    if (not tryReserveInjection(position))
    {
        return false;
    }
    publishInjection(position, &task);
    return true;
}

bool FiberScheduler::tryReserveInjection(size_t& position)
{
    if (injectionQueue == nullptr)
    {
        return false;
    }

    position = fiberAtomicLoadSize(injectionTail);
    for (;;)
    {
        if (position - fiberAtomicLoadSize(injectionHead) >= injectionCapacity)
        {
            return false;
        }
        InjectionSlot& slot       = injectionQueue[position % injectionCapacity];
        const size_t   sequence   = fiberAtomicLoadSize(slot.sequence);
        const intptr_t difference = static_cast<intptr_t>(sequence - position);
        if (difference == 0)
        {
            size_t expected = position;
            if (fiberAtomicCompareExchangeSize(injectionTail, expected, position + 1))
            {
                return true;
            }
            position = expected;
        }
        else if (difference < 0)
        {
            return false;
        }
        else
        {
            position = fiberAtomicLoadSize(injectionTail);
        }
    }
}

void FiberScheduler::publishInjection(size_t position, FiberTask* task)
{
    InjectionSlot& slot = injectionQueue[position % injectionCapacity];
    slot.task           = task;
    if (task != nullptr)
    {
        task->nextReady     = nullptr;
        task->previousReady = nullptr;
        const size_t ready  = fiberAtomicFetchAddSize(injectionReady, 1) + 1;
        fiberAtomicFetchAddSize(readyFibers, 1);
        fiberAtomicFetchAddSize(globalReadyFibers, 1);

        size_t peak = fiberAtomicLoadSize(injectionPeak);
        while (ready > peak and not fiberAtomicCompareExchangeSize(injectionPeak, peak, ready)) {}
    }
    fiberAtomicStoreSize(slot.sequence, position + 1);
    if (task != nullptr)
    {
        notifyReadyWorkUnlocked();
    }
}

void FiberScheduler::discardInjectionTombstones()
{
    if (injectionQueue == nullptr)
    {
        return;
    }

    size_t position = fiberAtomicLoadSize(injectionHead);
    for (;;)
    {
        InjectionSlot& slot       = injectionQueue[position % injectionCapacity];
        const size_t   sequence   = fiberAtomicLoadSize(slot.sequence);
        const intptr_t difference = static_cast<intptr_t>(sequence - (position + 1));
        if (difference != 0 or slot.task != nullptr)
        {
            return;
        }
        size_t expected = position;
        if (not fiberAtomicCompareExchangeSize(injectionHead, expected, position + 1))
        {
            position = expected;
            continue;
        }
        fiberAtomicStoreSize(slot.sequence, position + injectionCapacity);
        position += 1;
    }
}

FiberTask* FiberScheduler::popInjection()
{
    if (injectionQueue == nullptr)
    {
        return nullptr;
    }

    size_t position = fiberAtomicLoadSize(injectionHead);
    for (;;)
    {
        InjectionSlot& slot       = injectionQueue[position % injectionCapacity];
        const size_t   sequence   = fiberAtomicLoadSize(slot.sequence);
        const intptr_t difference = static_cast<intptr_t>(sequence - (position + 1));
        if (difference == 0)
        {
            size_t expected = position;
            if (not fiberAtomicCompareExchangeSize(injectionHead, expected, position + 1))
            {
                position = expected;
                continue;
            }

            FiberTask* task = slot.task;
            slot.task       = nullptr;
            fiberAtomicStoreSize(slot.sequence, position + injectionCapacity);
            position += 1;
            if (task == nullptr)
            {
                continue;
            }
            const size_t previousReady = fiberAtomicFetchSubSize(injectionReady, 1);
            SC_FIBERS_ASSERT_RELEASE(previousReady > 0);
            SC_FIBERS_ASSERT_RELEASE(fiberAtomicLoadSize(readyFibers) > 0);
            fiberAtomicFetchSubSize(readyFibers, 1);
            SC_FIBERS_ASSERT_RELEASE(fiberAtomicLoadSize(globalReadyFibers) > 0);
            fiberAtomicFetchSubSize(globalReadyFibers, 1);
            discardInjectionTombstones();
            return task;
        }
        if (difference < 0)
        {
            return nullptr;
        }
        position = fiberAtomicLoadSize(injectionHead);
    }
}

size_t FiberScheduler::popInjectionTasks(Span<FiberTask*> tasks)
{
    if (injectionQueue == nullptr or tasks.empty())
    {
        return 0;
    }

    size_t position = fiberAtomicLoadSize(injectionHead);
    for (;;)
    {
        size_t numClaimedSlots = 0;
        while (numClaimedSlots < tasks.sizeInElements())
        {
            const size_t   slotPosition = position + numClaimedSlots;
            InjectionSlot& slot         = injectionQueue[slotPosition % injectionCapacity];
            const size_t   sequence     = fiberAtomicLoadSize(slot.sequence);
            if (static_cast<intptr_t>(sequence - (slotPosition + 1)) != 0)
            {
                break;
            }
            numClaimedSlots += 1;
        }
        if (numClaimedSlots == 0)
        {
            return 0;
        }

        size_t expected = position;
        if (not fiberAtomicCompareExchangeSize(injectionHead, expected, position + numClaimedSlots))
        {
            position = expected;
            continue;
        }

        size_t numTasks = 0;
        for (size_t claimedIndex = 0; claimedIndex < numClaimedSlots; ++claimedIndex)
        {
            const size_t   slotPosition = position + claimedIndex;
            InjectionSlot& slot         = injectionQueue[slotPosition % injectionCapacity];
            FiberTask*     task         = slot.task;
            slot.task                   = nullptr;
            if (task != nullptr)
            {
                tasks[numTasks++] = task;
            }
        }

        if (numTasks != 0)
        {
            const size_t previousInjectionReady = fiberAtomicFetchSubSize(injectionReady, numTasks);
            SC_FIBERS_ASSERT_RELEASE(previousInjectionReady >= numTasks);
            const size_t previousReady = fiberAtomicFetchSubSize(readyFibers, numTasks);
            SC_FIBERS_ASSERT_RELEASE(previousReady >= numTasks);
            const size_t previousGlobalReady = fiberAtomicFetchSubSize(globalReadyFibers, numTasks);
            SC_FIBERS_ASSERT_RELEASE(previousGlobalReady >= numTasks);
        }

        for (size_t claimedIndex = 0; claimedIndex < numClaimedSlots; ++claimedIndex)
        {
            const size_t slotPosition = position + claimedIndex;
            fiberAtomicStoreSize(injectionQueue[slotPosition % injectionCapacity].sequence,
                                 slotPosition + injectionCapacity);
        }
        if (numTasks != 0)
        {
            discardInjectionTombstones();
            return numTasks;
        }
        position += numClaimedSlots;
    }
}

void FiberScheduler::pushReadyUnlocked(FiberTask& task)
{
    if (injectionQueue != nullptr)
    {
        InjectionLockGuard guard(*this);
        if (tryPushInjectionUnlocked(task))
        {
            return;
        }
        injectionSpills += 1;
    }
    task.nextReady     = nullptr;
    task.previousReady = nullptr;
    fiberAtomicFetchAddSize(readyFibers, 1);
    fiberAtomicFetchAddSize(globalReadyFibers, 1);
    if (readyTail == nullptr)
    {
        readyHead = &task;
        readyTail = &task;
    }
    else
    {
        readyTail->nextReady = &task;
        readyTail            = &task;
    }
    notifyReadyWorkUnlocked();
}

void FiberScheduler::pushReadyUnlocked(FiberTask& task, FiberWorker* preferredWorker)
{
    if (preferredWorker != nullptr and preferredWorker->localSchedulingActive and
        preferredWorker->localQueueScheduler == this)
    {
        const bool isDequeOwnedByCurrentWorker =
            preferredWorker->localDeque != nullptr and currentWorkerFor(*this) == preferredWorker;
        if (preferredWorker->localDeque == nullptr or isDequeOwnedByCurrentWorker)
        {
            pushWorkerReadyUnlocked(*preferredWorker, task);
            return;
        }
    }
    pushReadyUnlocked(task);
}

bool FiberScheduler::tryPushWorkerReadyDeque(FiberWorker& worker, FiberTask& task)
{
    SC_FIBERS_ASSERT_RELEASE(worker.localDeque != nullptr);
    const size_t top    = fiberAtomicLoadSize(worker.localDequeTop);
    const size_t bottom = fiberAtomicLoadSize(worker.localDequeBottom);
    // `top` is advanced by thieves, `bottom` by the owner. Full/empty checks use the published indices only; slots can
    // contain stale pointers after pop/steal and are overwritten by the next owning push.
    if (bottom - top >= worker.localDequeCapacity)
    {
        return false;
    }

    const size_t tailIndex       = bottom % worker.localDequeCapacity;
    worker.localDeque[tailIndex] = &task;
    task.nextReady               = nullptr;
    task.previousReady           = nullptr;
    // Count the ready task before publishing `bottom`; after `bottom` advances, thieves can immediately own the slot.
    fiberAtomicFetchAddSize(readyFibers, 1);
    // Publish the task pointer before advancing bottom; thieves acquire bottom before reading the slot.
    fiberAtomicStoreSize(worker.localDequeBottom, bottom + 1);
    const size_t readyFibersForWorker = bottom + 1 - top;
    if (readyFibersForWorker > worker.localReadyPeakFibers)
    {
        worker.localReadyPeakFibers = readyFibersForWorker;
    }
    notifyReadyWorkUnlocked();
    return true;
}

void FiberScheduler::pushWorkerReadyUnlocked(FiberWorker& worker, FiberTask& task)
{
    if (worker.localDeque != nullptr)
    {
        if (not tryPushWorkerReadyDeque(worker, task))
        {
            worker.localSpilledFibers += 1;
            pushReadyUnlocked(task);
        }
        return;
    }

    task.nextReady     = nullptr;
    task.previousReady = worker.localReadyTail;
    fiberAtomicFetchAddSize(readyFibers, 1);
    worker.localReadyFibers += 1;
    if (worker.localReadyFibers > worker.localReadyPeakFibers)
    {
        worker.localReadyPeakFibers = worker.localReadyFibers;
    }
    if (worker.localReadyTail == nullptr)
    {
        worker.localReadyHead = &task;
        worker.localReadyTail = &task;
    }
    else
    {
        worker.localReadyTail->nextReady = &task;
        worker.localReadyTail            = &task;
    }
    notifyReadyWorkUnlocked();
}

FiberTask* FiberScheduler::popReadyUnlocked()
{
    FiberTask* task = readyHead;
    if (task == nullptr)
    {
        return popInjection();
    }

    readyHead           = task->nextReady;
    task->nextReady     = nullptr;
    task->previousReady = nullptr;
    SC_FIBERS_ASSERT_RELEASE(fiberAtomicLoadSize(readyFibers) > 0);
    fiberAtomicFetchSubSize(readyFibers, 1);
    SC_FIBERS_ASSERT_RELEASE(fiberAtomicLoadSize(globalReadyFibers) > 0);
    fiberAtomicFetchSubSize(globalReadyFibers, 1);
    if (readyHead == nullptr)
    {
        readyTail = nullptr;
    }
    return task;
}

FiberTask* FiberScheduler::popReadyBatchUnlocked(FiberWorker& worker)
{
    static constexpr size_t SpillBatchCapacity = 4;

    SC_FIBERS_ASSERT_RELEASE(worker.localDeque != nullptr);
    if (readyHead == nullptr)
    {
        return popInjectionBatch(worker);
    }

    FiberTask* task = popReadyUnlocked();
    if (task == nullptr)
    {
        return nullptr;
    }

    const size_t top          = fiberAtomicLoadSize(worker.localDequeTop);
    const size_t bottom       = fiberAtomicLoadSize(worker.localDequeBottom);
    const size_t dequeEntries = bottom >= top ? bottom - top : 0;
    SC_FIBERS_ASSERT_RELEASE(dequeEntries <= worker.localDequeCapacity);
    size_t availableEntries = worker.localDequeCapacity - dequeEntries;
    if (availableEntries > SpillBatchCapacity - 1)
    {
        availableEntries = SpillBatchCapacity - 1;
    }

    FiberTask* retainedTasks[SpillBatchCapacity - 1] = {};
    size_t     numRetainedTasks                      = 0;
    while (numRetainedTasks < availableEntries and readyHead != nullptr)
    {
        FiberTask* retainedTask = popReadyUnlocked();
        if (retainedTask == nullptr)
        {
            break;
        }
        retainedTasks[numRetainedTasks++] = retainedTask;
    }

    // Reverse insertion preserves the source queue's FIFO order when the owner later pops its LIFO deque.
    for (size_t retainedIndex = numRetainedTasks; retainedIndex > 0; --retainedIndex)
    {
        FiberTask& retainedTask = *retainedTasks[retainedIndex - 1];
        moveActiveToWorkerUnlocked(retainedTask, worker);
        SC_FIBERS_ASSERT_RELEASE(tryPushWorkerReadyDeque(worker, retainedTask));
    }
    return task;
}

FiberTask* FiberScheduler::popInjectionBatch(FiberWorker& worker)
{
    static constexpr size_t InjectionBatchCapacity = 16;
    static constexpr size_t SingleWorkerCapacity   = 4;

    SC_FIBERS_ASSERT_RELEASE(worker.localDeque != nullptr);
    const size_t top          = fiberAtomicLoadSize(worker.localDequeTop);
    const size_t bottom       = fiberAtomicLoadSize(worker.localDequeBottom);
    const size_t dequeEntries = bottom >= top ? bottom - top : 0;
    SC_FIBERS_ASSERT_RELEASE(dequeEntries <= worker.localDequeCapacity);
    size_t       claimCapacity  = 1 + worker.localDequeCapacity - dequeEntries;
    const bool   hasPeerWorkers = workerPool != nullptr and workerPool->workers.sizeInElements() > 1;
    const size_t batchCapacity  = hasPeerWorkers ? InjectionBatchCapacity : SingleWorkerCapacity;
    if (claimCapacity > batchCapacity)
    {
        claimCapacity = batchCapacity;
    }

    FiberTask*   claimedTasks[InjectionBatchCapacity] = {};
    const size_t numClaimedTasks                      = popInjectionTasks({claimedTasks, claimCapacity});
    if (numClaimedTasks == 0)
    {
        return nullptr;
    }

    const size_t claimed = numClaimedTasks;
    size_t       peak    = fiberAtomicLoadSize(injectionClaimBatchPeak);
    while (claimed > peak and not fiberAtomicCompareExchangeSize(injectionClaimBatchPeak, peak, claimed)) {}

    FiberTask* task = claimedTasks[0];
    moveActiveToWorkerUnlocked(*task, worker);
    // Reverse insertion preserves FIFO injection order when the owner later pops its LIFO deque.
    for (size_t retainedIndex = numClaimedTasks; retainedIndex > 1; --retainedIndex)
    {
        FiberTask& retainedTask = *claimedTasks[retainedIndex - 1];
        moveActiveToWorkerUnlocked(retainedTask, worker);
        SC_FIBERS_ASSERT_RELEASE(tryPushWorkerReadyDeque(worker, retainedTask));
    }
    return task;
}

FiberTask* FiberScheduler::popReadyUnlocked(FiberWorker& worker, Span<FiberWorker> stealWorkers)
{
    FiberTask* task = popWorkerReadyUnlocked(worker);
    if (task != nullptr)
    {
        return task;
    }

    task = popReadyUnlocked();
    if (task != nullptr)
    {
        return task;
    }

    return fiberAtomicLoadSize(readyFibers) != 0 ? stealReadyUnlocked(worker, stealWorkers) : nullptr;
}

FiberTask* FiberScheduler::popWorkerReadyUnlocked(FiberWorker& worker)
{
    if (worker.localDeque != nullptr)
    {
        size_t bottom = fiberAtomicLoadSize(worker.localDequeBottom);
        if (bottom == fiberAtomicLoadSize(worker.localDequeTop))
        {
            return nullptr;
        }

        // The owner reserves the tail slot by moving `bottom` first, then races thieves only if this was the last item.
        bottom -= 1;
        fiberAtomicStoreSize(worker.localDequeBottom, bottom);
        fiberAtomicSequentialFence();

        size_t top = fiberAtomicLoadSize(worker.localDequeTop);
        if (top > bottom)
        {
            fiberAtomicStoreSize(worker.localDequeBottom, top);
            return nullptr;
        }

        const size_t tailIndex = bottom % worker.localDequeCapacity;
        FiberTask*   task      = worker.localDeque[tailIndex];
        SC_FIBERS_ASSERT_RELEASE(task != nullptr);
        if (top == bottom)
        {
            size_t expectedTop = top;
            if (not fiberAtomicCompareExchangeSize(worker.localDequeTop, expectedTop, top + 1))
            {
                task = nullptr;
            }
            fiberAtomicStoreSize(worker.localDequeBottom, top + 1);
        }
        if (task != nullptr)
        {
            SC_FIBERS_ASSERT_RELEASE(fiberAtomicLoadSize(readyFibers) > 0);
            fiberAtomicFetchSubSize(readyFibers, 1);
        }
        return task;
    }

    FiberTask* task = worker.localReadyTail;
    if (task == nullptr)
    {
        return nullptr;
    }

    worker.localReadyTail = task->previousReady;
    task->previousReady   = nullptr;
    task->nextReady       = nullptr;
    SC_FIBERS_ASSERT_RELEASE(fiberAtomicLoadSize(readyFibers) > 0);
    SC_FIBERS_ASSERT_RELEASE(worker.localReadyFibers > 0);
    fiberAtomicFetchSubSize(readyFibers, 1);
    worker.localReadyFibers -= 1;
    if (worker.localReadyTail == nullptr)
    {
        worker.localReadyHead = nullptr;
    }
    else
    {
        worker.localReadyTail->nextReady = nullptr;
    }
    return task;
}

FiberTask* FiberScheduler::stealWorkerReadyUnlocked(FiberWorker& worker)
{
    if (worker.localDeque != nullptr)
    {
        size_t top = fiberAtomicLoadSize(worker.localDequeTop);
        fiberAtomicSequentialFence();
        const size_t bottom = fiberAtomicLoadSize(worker.localDequeBottom);
        if (top >= bottom)
        {
            return nullptr;
        }

        const size_t headIndex = top % worker.localDequeCapacity;
        FiberTask*   task      = worker.localDeque[headIndex];
        SC_FIBERS_ASSERT_RELEASE(task != nullptr);
        // A thief owns the head slot only after advancing `top`; failed CAS means the owner or another thief won.
        if (not fiberAtomicCompareExchangeSize(worker.localDequeTop, top, top + 1))
        {
            return nullptr;
        }
        SC_FIBERS_ASSERT_RELEASE(fiberAtomicLoadSize(readyFibers) > 0);
        fiberAtomicFetchSubSize(readyFibers, 1);
        return task;
    }

    FiberTask* task = worker.localReadyHead;
    if (task == nullptr)
    {
        return nullptr;
    }

    worker.localReadyHead = task->nextReady;
    task->nextReady       = nullptr;
    task->previousReady   = nullptr;
    SC_FIBERS_ASSERT_RELEASE(fiberAtomicLoadSize(readyFibers) > 0);
    SC_FIBERS_ASSERT_RELEASE(worker.localReadyFibers > 0);
    fiberAtomicFetchSubSize(readyFibers, 1);
    worker.localReadyFibers -= 1;
    if (worker.localReadyHead == nullptr)
    {
        worker.localReadyTail = nullptr;
    }
    else
    {
        worker.localReadyHead->previousReady = nullptr;
    }
    return task;
}

FiberTask* FiberScheduler::stealReadyUnlocked(FiberWorker& worker, Span<FiberWorker> stealWorkers)
{
    static constexpr size_t NumVictimSamples   = 2;
    static constexpr size_t MaxStolenBatchSize = 4;

    const size_t numWorkers = stealWorkers.sizeInElements();
    if (numWorkers <= 1)
    {
        return nullptr;
    }

    worker.stealAttempts += 1;

    const size_t numVictimsToSample = numWorkers - 1 < NumVictimSamples ? numWorkers - 1 : NumVictimSamples;
    const size_t startIndex         = worker.stealCursor % numWorkers;
    size_t       sampledVictims     = 0;
    size_t       cursorAdvance      = 0;

    FiberWorker* victimWithMostReady = nullptr;
    size_t       mostReadyFibers     = 0;
    while (sampledVictims < numVictimsToSample and cursorAdvance < numWorkers)
    {
        FiberWorker& victim = stealWorkers[(startIndex + cursorAdvance) % numWorkers];
        cursorAdvance += 1;
        if (&victim == &worker)
        {
            continue;
        }

        sampledVictims += 1;
        worker.stealVictimProbes += 1;
        if (victim.localQueueScheduler != this)
        {
            continue;
        }

        size_t victimReadyFibers = victim.localReadyFibers;
        if (victim.localDeque != nullptr)
        {
            const size_t top    = fiberAtomicLoadSize(victim.localDequeTop);
            const size_t bottom = fiberAtomicLoadSize(victim.localDequeBottom);
            victimReadyFibers   = bottom >= top ? bottom - top : 0;
        }
        if (victimReadyFibers > mostReadyFibers)
        {
            victimWithMostReady = &victim;
            mostReadyFibers     = victimReadyFibers;
        }
    }
    worker.stealCursor = (startIndex + cursorAdvance) % numWorkers;
    if (victimWithMostReady == nullptr)
    {
        worker.failedSteals += 1;
        return nullptr;
    }

    FiberTask* stolenTasks[MaxStolenBatchSize] = {};
    size_t     numStolenTasks                  = 0;
    size_t     requestedBatchSize              = 1;
    if (worker.localDeque != nullptr)
    {
        const size_t top              = fiberAtomicLoadSize(worker.localDequeTop);
        const size_t bottom           = fiberAtomicLoadSize(worker.localDequeBottom);
        const size_t localReadyFibers = bottom >= top ? bottom - top : 0;
        SC_FIBERS_ASSERT_RELEASE(localReadyFibers <= worker.localDequeCapacity);
        requestedBatchSize = 1 + worker.localDequeCapacity - localReadyFibers;
        if (requestedBatchSize > MaxStolenBatchSize)
        {
            requestedBatchSize = MaxStolenBatchSize;
        }
    }
    if (requestedBatchSize > mostReadyFibers)
    {
        requestedBatchSize = mostReadyFibers;
    }
    while (numStolenTasks < requestedBatchSize)
    {
        FiberTask* stolenTask = stealWorkerReadyUnlocked(*victimWithMostReady);
        if (stolenTask == nullptr)
        {
            break;
        }
        SC_FIBERS_ASSERT_RELEASE(workerPool == nullptr or stolenTask->activeRegistryWorker != nullptr);
        stolenTask->preferredWorker = &worker;
        stolenTasks[numStolenTasks] = stolenTask;
        numStolenTasks += 1;
    }

    if (numStolenTasks == 0)
    {
        worker.failedSteals += 1;
        return nullptr;
    }

    worker.stolenFibers += numStolenTasks;
    worker.stolenBatches += 1;
    if (numStolenTasks > worker.stolenBatchPeak)
    {
        worker.stolenBatchPeak = numStolenTasks;
    }

    // Keep the source deque's FIFO steal order when the thief later pops its LIFO local deque.
    for (size_t taskIndex = numStolenTasks; taskIndex > 1; --taskIndex)
    {
        FiberTask& task = *stolenTasks[taskIndex - 1];
        SC_FIBERS_ASSERT_RELEASE(tryPushWorkerReadyDeque(worker, task));
    }
    return stolenTasks[0];
}

Result FiberScheduler::runReadyTask(FiberTask& task)
{
    FiberWorker worker;
    return runReadyTask(task, worker);
}

Result FiberScheduler::runReadyTask(FiberTask& task, FiberWorker& worker)
{
    FiberWorker* previousWorker = currentWorkerFor(*this);
    if (previousWorker != nullptr)
    {
        SC_FIBERS_ASSERT_RELEASE(previousWorker->workerTask == nullptr);
        currentFiberWorker = nullptr;
        previousWorker     = nullptr;
    }

    SC_TRY(worker.begin(*this));
    previousWorker     = currentFiberWorker;
    currentFiberWorker = &worker;

    SC_FIBERS_ASSERT_RELEASE(task.status() == FiberTaskStatus::Running);
    SC_FIBERS_ASSERT_RELEASE(task.runningWorker == nullptr);
    worker.workerTask  = &task;
    task.runningWorker = &worker;
    fiberAtomicFetchAddSize(worker.executedFibers, 1);
    trace(FiberTraceEventType::TaskStarted, &task, &worker);
    FiberStackClass* executingStackClass       = task.originStackClass;
    bool             incrementalStackPublished = false;
    Result           stackPublicationResult(true);
    if (executingStackClass != nullptr)
    {
        stackPublicationResult = executingStackClass->internal.get().publishExecution(
            task.originStackMemory, task.context(), incrementalStackPublished);
    }
    if (stackPublicationResult)
    {
        FiberContextOperations::switchTo(worker.rootContext(), task.context());
    }
    else
    {
        finishCurrentTask(task, stackPublicationResult);
    }
    if (incrementalStackPublished)
    {
        executingStackClass->internal.get().clearExecution(task.context());
    }
    FiberWorker*     preferredReadyWorker = nullptr;
    FiberTaskPool*   completedOriginPool  = nullptr;
    FiberTaskClass*  completedTaskClass   = nullptr;
    FiberStackClass* completedStackClass  = nullptr;
    FiberTaskGroup*  completedGroup       = nullptr;
    FiberCounter*    completedCounter     = nullptr;
    Span<char>       completedStackMemory;
    bool             completedTask = false;
    // A published suspension may resume and complete on a peer before this invocation finishes bookkeeping.
    const bool returnedCompleted = task.status() == FiberTaskStatus::Completing;
    if (returnedCompleted)
    {
        trace(FiberTraceEventType::TaskCompleted, &task, &worker, task.taskResult ? 1 : 0);
    }
    const bool preparedOwnerReady = preparePreferredWorkerReadyPublish(task, worker, preferredReadyWorker);
    if (preparedOwnerReady)
    {
        SC_FIBERS_ASSERT_RELEASE(task.runningWorker == nullptr);
        SC_FIBERS_ASSERT_RELEASE(worker.workerTask == nullptr);
    }
    else if (returnedCompleted and task.activeRegistryWorker != nullptr)
    {
        worker.completedFibers += 1;
        unlinkWorkerActive(task);
        if (task.stackOwner != nullptr)
        {
            static_cast<FiberVirtualStackInternal*>(task.stackOwner)->releaseStack();
            task.stackOwner = nullptr;
        }
        completedGroup = task.originGroup;
        if (completedGroup == nullptr)
        {
            completedOriginPool  = task.originPool;
            completedTaskClass   = task.originTaskClass;
            task.originPool      = nullptr;
            task.originTaskClass = nullptr;
        }
        completedCounter       = task.completionCounter;
        task.completionCounter = nullptr;
        completedStackClass    = task.originStackClass;
        completedStackMemory   = task.originStackMemory;
        task.originStackClass  = nullptr;
        task.originStackMemory = {};
        task.runningWorker     = nullptr;
        worker.workerTask      = nullptr;
        completedTask          = true;

        fiberTaskStatusStore(task.taskStatus, FiberTaskStatus::Completed);
        const size_t previousActiveFibers = fiberAtomicFetchSubSize(activeFibers, 1);
        SC_FIBERS_ASSERT_RELEASE(previousActiveFibers > 0);
        if (completedCounter != nullptr)
        {
            SC_FIBERS_TRUST_RESULT(done(*completedCounter));
        }
        if (completedOriginPool != nullptr)
        {
            FiberCounter* availableCounter = completedOriginPool->popAvailabilityWaiterForNotification();
            if (availableCounter != nullptr)
            {
                SC_FIBERS_TRUST_RESULT(done(*availableCounter));
            }
        }
        if (previousActiveFibers == 1 and workerPool != nullptr)
        {
            workerPool->wakeAllWorkers();
        }
    }
    else
    {
        LockGuard          guard(*this, LockCategory::Completion);
        InjectionLockGuard injectionGuard(*this);
        publishSuspensionUnlocked(task);
        if (returnedCompleted)
        {
            task.cancellationToken = FiberCancellationToken();
            worker.completedFibers += 1;
            unlinkActiveUnlocked(task);
            if (task.stackOwner != nullptr)
            {
                static_cast<FiberVirtualStackInternal*>(task.stackOwner)->releaseStack();
                task.stackOwner = nullptr;
            }
            if (task.completionCounter != nullptr)
            {
                SC_FIBERS_TRUST_RESULT(doneUnlocked(*task.completionCounter));
                task.completionCounter = nullptr;
            }
            completedGroup = task.originGroup;
            if (completedGroup == nullptr)
            {
                completedOriginPool  = task.originPool;
                completedTaskClass   = task.originTaskClass;
                task.originPool      = nullptr;
                task.originTaskClass = nullptr;
            }
            completedStackClass    = task.originStackClass;
            completedStackMemory   = task.originStackMemory;
            task.originStackClass  = nullptr;
            task.originStackMemory = {};
            completedTask          = true;
        }
        if (task.runningWorker == &worker)
        {
            task.runningWorker = nullptr;
        }
        if (worker.workerTask == &task)
        {
            worker.workerTask = nullptr;
        }
        if (completedTask)
        {
            fiberTaskStatusStore(task.taskStatus, FiberTaskStatus::Completed);
            const size_t previousActiveFibers = fiberAtomicFetchSubSize(activeFibers, 1);
            SC_FIBERS_ASSERT_RELEASE(previousActiveFibers > 0);
            if (completedOriginPool != nullptr)
            {
                FiberCounter* availableCounter = completedOriginPool->popAvailabilityWaiterForNotification();
                if (availableCounter != nullptr)
                {
                    SC_FIBERS_TRUST_RESULT(doneUnlocked(*availableCounter));
                }
            }
            if (previousActiveFibers == 1 and workerPool != nullptr)
            {
                // Every parked worker must recheck the now-empty scheduler before the pool can join.
                workerPool->wakeAllWorkers();
            }
        }
    }
    if (completedStackClass != nullptr)
    {
        FiberStack completedStack(completedStackMemory);
        SC_FIBERS_TRUST_RESULT(completedStackClass->release(completedStack));
    }
    if (completedTaskClass != nullptr)
    {
        SC_FIBERS_TRUST_RESULT(completedTaskClass->release(task));
    }
    if (preferredReadyWorker != nullptr and not tryPushWorkerReadyDeque(*preferredReadyWorker, task))
    {
        LockGuard guard(*this, LockCategory::Completion);
        preferredReadyWorker->localSpilledFibers += 1;
        pushReadyUnlocked(task);
    }
    currentFiberWorker = previousWorker;
    worker.end();
    return Result(true);
}

bool FiberScheduler::preparePreferredWorkerReadyPublish(FiberTask& task, FiberWorker& worker,
                                                        FiberWorker*& outPreferredWorker)
{
    outPreferredWorker = nullptr;
    if (task.suspendAction != FiberTaskSuspendAction::Ready)
    {
        return false;
    }

    FiberWorker* preferredWorker = task.preferredWorker;
    if (preferredWorker != &worker or preferredWorker->localDeque == nullptr or
        not preferredWorker->localSchedulingActive or preferredWorker->localQueueScheduler != this)
    {
        return false;
    }

    task.suspendAction        = FiberTaskSuspendAction::None;
    task.suspendCounter       = nullptr;
    task.suspendInterruptible = false;
    SC_FIBERS_ASSERT_RELEASE(
        fiberTaskStatusCompareExchange(task.taskStatus, FiberTaskStatus::Running, FiberTaskStatus::Ready));
    outPreferredWorker = preferredWorker;
    return true;
}

void FiberScheduler::publishSuspensionUnlocked(FiberTask& task)
{
    if (task.suspendAction == FiberTaskSuspendAction::None)
    {
        return;
    }

    FiberTaskSuspendAction suspendAction = task.suspendAction;
    FiberCounter*          counter       = task.suspendCounter;
    const bool             interruptible = task.suspendInterruptible;

    task.suspendAction        = FiberTaskSuspendAction::None;
    task.suspendCounter       = nullptr;
    task.suspendInterruptible = false;

    if (suspendAction == FiberTaskSuspendAction::Ready)
    {
        fiberTaskStatusStore(task.taskStatus, FiberTaskStatus::Ready);
        pushReadyUnlocked(task, task.preferredWorker);
        return;
    }

    SC_FIBERS_ASSERT_RELEASE(suspendAction == FiberTaskSuspendAction::CounterWait);
    SC_FIBERS_ASSERT_RELEASE(fiberTaskStatusIsSuspending(task.taskStatus));
    SC_FIBERS_ASSERT_RELEASE(counter != nullptr);
    if (fiberAtomicLoadSize(counter->counterValue) == 0 or (interruptible and task.isCancellationRequested()))
    {
        fiberTaskStatusStore(task.taskStatus, FiberTaskStatus::Ready);
        pushReadyUnlocked(task, task.preferredWorker);
        return;
    }

    fiberTaskStatusStore(task.taskStatus, FiberTaskStatus::Waiting);
    task.nextWaiting          = nullptr;
    task.waitingCounter       = counter;
    task.suspendInterruptible = interruptible;
    if (counter->waitingTail == nullptr)
    {
        counter->waitingHead = &task;
        counter->waitingTail = &task;
    }
    else
    {
        counter->waitingTail->nextWaiting = &task;
        counter->waitingTail              = &task;
    }
}

void FiberScheduler::finishCurrentTask(FiberTask& task, Result result)
{
    FiberWorker* worker = static_cast<FiberWorker*>(task.runningWorker);
    SC_FIBERS_ASSERT_RELEASE(worker != nullptr);
    SC_FIBERS_ASSERT_RELEASE(worker->workerTask == &task);
    SC_FIBERS_ASSERT_RELEASE(worker->scheduler() == this);

    task.taskResult      = result;
    task.suspendAction   = FiberTaskSuspendAction::None;
    task.suspendCounter  = nullptr;
    task.preferredWorker = nullptr;
    SC_FIBERS_ASSERT_RELEASE(
        fiberTaskStatusCompareExchange(task.taskStatus, FiberTaskStatus::Running, FiberTaskStatus::Completing));
}

Result FiberScheduler::cancelTaskUnlocked(FiberTask& task)
{
    fiberTaskCancellationStore(task.cancelRequested, true);
    if (task.status() == FiberTaskStatus::Waiting and task.waitingCounter != nullptr and task.suspendInterruptible)
    {
        SC_FIBERS_ASSERT_RELEASE(removeCounterWaiterUnlocked(*task.waitingCounter, task));
        task.waitingCounter       = nullptr;
        task.suspendInterruptible = false;
        fiberTaskStatusStore(task.taskStatus, FiberTaskStatus::Ready);
        pushReadyUnlocked(task, task.preferredWorker);
    }
    return Result(true);
}

void FiberScheduler::linkActiveUnlocked(FiberTask& task)
{
    task.nextActive     = activeHead;
    task.previousActive = nullptr;
    if (activeHead != nullptr)
    {
        activeHead->previousActive = &task;
    }
    activeHead = &task;
}

void FiberScheduler::unlinkActiveUnlocked(FiberTask& task)
{
    FiberWorker* registryWorker = task.activeRegistryWorker;
    if (registryWorker != nullptr)
    {
        fiberSchedulerLock(registryWorker->activeRegistryLock);
        if (task.previousActive != nullptr)
        {
            task.previousActive->nextActive = task.nextActive;
        }
        else
        {
            SC_FIBERS_ASSERT_RELEASE(registryWorker->activeHead == &task);
            registryWorker->activeHead = task.nextActive;
        }
        if (task.nextActive != nullptr)
        {
            task.nextActive->previousActive = task.previousActive;
        }
        task.nextActive           = nullptr;
        task.previousActive       = nullptr;
        task.activeRegistryWorker = nullptr;
        fiberSchedulerUnlock(registryWorker->activeRegistryLock);
        return;
    }

    if (task.previousActive != nullptr)
    {
        task.previousActive->nextActive = task.nextActive;
    }
    else
    {
        SC_FIBERS_ASSERT_RELEASE(activeHead == &task);
        activeHead = task.nextActive;
    }
    if (task.nextActive != nullptr)
    {
        task.nextActive->previousActive = task.previousActive;
    }
    task.nextActive     = nullptr;
    task.previousActive = nullptr;
}

void FiberScheduler::moveActiveToWorkerUnlocked(FiberTask& task, FiberWorker& worker)
{
    if (task.activeRegistryWorker != nullptr or workerPool == nullptr)
    {
        return;
    }

    bool isPoolWorker = false;
    for (FiberWorker& poolWorker : workerPool->workers)
    {
        if (&poolWorker == &worker)
        {
            isPoolWorker = true;
            break;
        }
    }
    if (not isPoolWorker)
    {
        return;
    }

    InjectionLockGuard injectionGuard(*this);

    if (task.previousActive != nullptr)
    {
        task.previousActive->nextActive = task.nextActive;
    }
    else
    {
        SC_FIBERS_ASSERT_RELEASE(activeHead == &task);
        activeHead = task.nextActive;
    }
    if (task.nextActive != nullptr)
    {
        task.nextActive->previousActive = task.previousActive;
    }

    fiberSchedulerLock(worker.activeRegistryLock);
    task.nextActive           = worker.activeHead;
    task.previousActive       = nullptr;
    task.activeRegistryWorker = &worker;
    if (worker.activeHead != nullptr)
    {
        worker.activeHead->previousActive = &task;
    }
    worker.activeHead = &task;
    fiberSchedulerUnlock(worker.activeRegistryLock);
}

void FiberScheduler::adoptWorkerReadyUnlocked(FiberWorker& worker)
{
    if (worker.localDeque != nullptr)
    {
        const size_t top    = fiberAtomicLoadSize(worker.localDequeTop);
        const size_t bottom = fiberAtomicLoadSize(worker.localDequeBottom);
        SC_FIBERS_ASSERT_RELEASE(bottom >= top and bottom - top <= worker.localDequeCapacity);
        for (size_t index = top; index < bottom; ++index)
        {
            FiberTask* task = worker.localDeque[index % worker.localDequeCapacity];
            SC_FIBERS_ASSERT_RELEASE(task != nullptr);
            moveActiveToWorkerUnlocked(*task, worker);
        }
        return;
    }

    FiberTask* task = worker.localReadyHead;
    while (task != nullptr)
    {
        FiberTask* next = task->nextReady;
        moveActiveToWorkerUnlocked(*task, worker);
        task = next;
    }
}

void FiberScheduler::unlinkWorkerActive(FiberTask& task)
{
    FiberWorker* registryWorker = task.activeRegistryWorker;
    SC_FIBERS_ASSERT_RELEASE(registryWorker != nullptr);
    fiberSchedulerLock(registryWorker->activeRegistryLock);
    task.cancellationToken = FiberCancellationToken();
    if (task.previousActive != nullptr)
    {
        task.previousActive->nextActive = task.nextActive;
    }
    else
    {
        SC_FIBERS_ASSERT_RELEASE(registryWorker->activeHead == &task);
        registryWorker->activeHead = task.nextActive;
    }
    if (task.nextActive != nullptr)
    {
        task.nextActive->previousActive = task.previousActive;
    }
    task.nextActive           = nullptr;
    task.previousActive       = nullptr;
    task.activeRegistryWorker = nullptr;
    fiberSchedulerUnlock(registryWorker->activeRegistryLock);
}

void FiberScheduler::cancelWorkerActiveUnlocked(FiberWorker& worker, FiberCancellationTokenSource* tokenSource)
{
    fiberSchedulerLock(worker.activeRegistryLock);
    FiberTask* task = worker.activeHead;
    while (task != nullptr)
    {
        FiberTask* next = task->nextActive;
        if (tokenSource == nullptr or task->cancellationToken.source == tokenSource)
        {
            SC_FIBERS_TRUST_RESULT(cancelTaskUnlocked(*task));
        }
        task = next;
    }
    fiberSchedulerUnlock(worker.activeRegistryLock);
}

bool FiberScheduler::removeCounterWaiterUnlocked(FiberCounter& counter, FiberTask& task)
{
    FiberTask* previous = nullptr;
    FiberTask* current  = counter.waitingHead;
    while (current != nullptr)
    {
        FiberTask* next = current->nextWaiting;
        if (current == &task)
        {
            if (previous == nullptr)
            {
                counter.waitingHead = next;
            }
            else
            {
                previous->nextWaiting = next;
            }
            if (counter.waitingTail == &task)
            {
                counter.waitingTail = previous;
            }
            task.nextWaiting = nullptr;
            return true;
        }
        previous = current;
        current  = next;
    }
    return false;
}

void FiberScheduler::wakeCounterWaitersUnlocked(FiberCounter& counter)
{
    FiberTask* task     = counter.waitingHead;
    counter.waitingHead = nullptr;
    counter.waitingTail = nullptr;

    while (task != nullptr)
    {
        FiberTask* next            = task->nextWaiting;
        task->nextWaiting          = nullptr;
        task->waitingCounter       = nullptr;
        task->suspendInterruptible = false;
        fiberTaskStatusStore(task->taskStatus, FiberTaskStatus::Ready);
        pushReadyUnlocked(*task, task->preferredWorker);
        task = next;
    }
}

Result FiberContextOperations::captureCurrent(FiberContext& context)
{
#if SC_COMPILER_FILC
    context.platform             = {};
    context.platform.ownerThread = &fiberContextThreadIdentity;
#elif SC_PLATFORM_WINDOWS
    RtlCaptureContext(&context.platform.context);
#endif
    context.stackBottom   = nullptr;
    context.stackSize     = 0;
    context.asanFakeStack = nullptr;
    context.initialized   = true;
    return Result(true);
}

#if SC_PLATFORM_OPENBSD
static Result prepareOpenBSDFiberStack(Span<char>& stack)
{
    const size_t pageSize  = fiberAllocatorPageSize();
    const size_t spanBegin = reinterpret_cast<size_t>(stack.data());
    const size_t spanEnd   = spanBegin + stack.sizeInBytes();
    // sigaltstack remaps the pages wholly inside the span, excluding an aligned bottom guard page.
    const size_t mappedBegin = (spanBegin + pageSize) & ~(pageSize - 1);
    const size_t mappedEnd   = spanEnd & ~(pageSize - 1);
    if (stack.sizeInBytes() < MINSIGSTKSZ or mappedEnd <= mappedBegin or
        mappedEnd - mappedBegin < FiberStackMinimumSize)
        return Result::Error(FibersResultCategory, FibersError::StorageTooSmall);

    // The remap zeroes the new stack pages. Preserve any unused high-water prefix.
    char* const  mappedMemory = reinterpret_cast<char*>(mappedBegin);
    size_t       unusedBytes  = 0;
    const size_t mappedBytes  = mappedEnd - mappedBegin;
    while (unusedBytes < mappedBytes and ::memcmp(mappedMemory + unusedBytes, &FiberStackHighWaterMark, 1) == 0)
        ++unusedBytes;

    sigset_t blockedSignals;
    sigset_t previousSignals;
    if (::sigfillset(&blockedSignals) != 0 or ::pthread_sigmask(SIG_SETMASK, &blockedSignals, &previousSignals) != 0)
        return Result::Error(FibersResultCategory, FibersError::SignalStackInstallFailed);

    stack_t previousStack  = {};
    stack_t temporaryStack = {};
    temporaryStack.ss_sp   = stack.data();
    temporaryStack.ss_size = stack.sizeInBytes();
    const bool canInstall  = ::sigaltstack(nullptr, &previousStack) == 0 and (previousStack.ss_flags & SS_DISABLE) != 0;
    const bool installed   = canInstall and ::sigaltstack(&temporaryStack, nullptr) == 0;
    const bool restored    = not installed or ::sigaltstack(&previousStack, nullptr) == 0;
    const bool maskRestored = ::pthread_sigmask(SIG_SETMASK, &previousSignals, nullptr) == 0;
    if (not restored or not maskRestored)
        return Result::Error(FibersResultCategory, FibersError::SignalStackRestoreFailed);
    if (not installed)
        return Result::Error(FibersResultCategory, FibersError::SignalStackInstallFailed);

    ::memset(mappedMemory, static_cast<unsigned char>(FiberStackHighWaterMark), unusedBytes);
    stack = {mappedMemory, mappedBytes};
    return Result(true);
}
#endif

Result FiberContextOperations::create(FiberContext& context, Span<char> stack, FiberContextEntry entry, void* userData,
                                      bool nativeStackMapping)
{
    if (entry == nullptr)
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidProcedure);
    }
    if (not FiberStack(stack).isUsable())
    {
        return Result::Error(FibersResultCategory, FibersError::StorageTooSmall);
    }
#if SC_PLATFORM_OPENBSD
    if (not nativeStackMapping)
    {
        SC_TRY(prepareOpenBSDFiberStack(stack));
    }
#else
    (void)nativeStackMapping;
#endif

#if SC_COMPILER_FILC
    // Caller storage cannot represent the runtime's hidden, garbage-collected stack.
    (void)context;
    (void)userData;
    return Result::Error(FibersResultCategory, FibersError::OperationUnsupported);
#else
    const size_t usableStackSize = FiberStack(stack).usableSizeInBytes();
    char*        stackTop        = stack.data() + stack.sizeInBytes();
    stackTop                     = static_cast<char*>(alignDown(stackTop, FiberStackAlignment));

#if SC_PLATFORM_WINDOWS
    RtlCaptureContext(&context.platform.context);
#if defined(_M_X64)
    stackTop -= 40;
    *reinterpret_cast<void**>(stackTop) = nullptr;
    context.platform.context.Rip        = reinterpret_cast<DWORD64>(&fiberContextTrampoline);
    context.platform.context.Rsp        = reinterpret_cast<DWORD64>(stackTop);
    context.platform.context.Rcx        = reinterpret_cast<DWORD64>(entry);
    context.platform.context.Rdx        = reinterpret_cast<DWORD64>(userData);
#elif defined(_M_ARM64)
    context.platform.context.Pc = reinterpret_cast<DWORD64>(&fiberContextTrampoline);
    context.platform.context.Sp = reinterpret_cast<DWORD64>(stackTop);
    context.platform.context.X0 = reinterpret_cast<DWORD64>(entry);
    context.platform.context.X1 = reinterpret_cast<DWORD64>(userData);
    context.platform.stackBase  = stackTop;
    context.platform.stackLimit = stack.data();
#else
#error "Unsupported Windows Fibers context architecture"
#endif
#elif SC_PLATFORM_INTEL && SC_PLATFORM_64_BIT
    stackTop -= 16;
    *reinterpret_cast<void**>(stackTop) = reinterpret_cast<void*>(&SC_fiberContextTrampoline);
    context.platform.rsp                = stackTop;
    context.platform.r12                = reinterpret_cast<void*>(entry);
    context.platform.r13                = userData;
#elif SC_PLATFORM_ARM64
#if SC_PLATFORM_OPENBSD
    // OpenBSD validates the interrupted stack pointer against MAP_STACK before handling a page fault.
    // Keep the initial pointer inside the mapping instead of at its exclusive end.
    stackTop -= FiberStackAlignment;
#endif
    context.platform.sp  = stackTop;
    context.platform.x19 = reinterpret_cast<void*>(entry);
    context.platform.x20 = userData;
    context.platform.x30 = reinterpret_cast<void*>(&SC_fiberContextTrampoline);
#endif

    context.stackBottom   = stack.data();
    context.stackSize     = usableStackSize;
    context.asanFakeStack = nullptr;
    context.initialized   = true;
    return Result(true);
#endif
}

bool FiberContextOperations::supportsRuntimeOwnedStacks()
{
#if SC_COMPILER_FILC && defined(__GLIBC__)
    return true;
#else
    return false;
#endif
}

Result FiberContextOperations::createRuntimeOwned(FiberContext& context, size_t stackSize, FiberContextEntry entry,
                                                  void* userData)
{
    if (entry == nullptr)
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidProcedure);
    }
    if (stackSize < FiberStackMinimumSize)
    {
        return Result::Error(FibersResultCategory, FibersError::StorageTooSmall);
    }
#if SC_COMPILER_FILC && defined(__GLIBC__)
    context.platform.runtimeContext = zfiber_context_new();
    context.platform.ownerThread    = &fiberContextThreadIdentity;
    context.platform.entry          = entry;
    context.platform.userData       = userData;
    auto* runtimeContext            = static_cast<zfiber_context*>(context.platform.runtimeContext);
    zfiber_context_getcontext(runtimeContext);
    zfiber_context_makecontext(runtimeContext, stackSize, fiberContextRuntimeEntry);
    context.stackBottom   = nullptr;
    context.stackSize     = stackSize;
    context.asanFakeStack = nullptr;
    context.initialized   = true;
    return Result(true);
#else
    (void)context;
    (void)userData;
    return Result::Error(FibersResultCategory, FibersError::OperationUnsupported);
#endif
}

Result FiberContextOperations::switchToChecked(FiberContext& from, FiberContext& to)
{
    if (not from.initialized or not to.initialized)
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidState);
    }
#if SC_COMPILER_FILC
    if (not supportsRuntimeOwnedStacks())
    {
        return Result::Error(FibersResultCategory, FibersError::OperationUnsupported);
    }
    if (from.platform.ownerThread != &fiberContextThreadIdentity or
        to.platform.ownerThread != &fiberContextThreadIdentity)
    {
        return Result::Error(FibersResultCategory, FibersError::WrongExecutionContext);
    }
    if (to.platform.runtimeContext == nullptr)
    {
        return Result::Error(FibersResultCategory, FibersError::InvalidState);
    }
#endif
    switchTo(from, to);
    return Result(true);
}

void FiberContextOperations::switchTo(FiberContext& from, FiberContext& to) { switchTo(from, to, false); }

void FiberContextOperations::switchToAndFinish(FiberContext& from, FiberContext& to)
{
    switchTo(from, to, true);
    SC_FIBERS_ASSERT_RELEASE(false);
    Assert::unreachable();
}

void FiberContextOperations::switchTo(FiberContext& from, FiberContext& to, bool finish)
{
    SC_FIBERS_ASSERT_RELEASE(from.initialized);
    SC_FIBERS_ASSERT_RELEASE(to.initialized);

    fiberContextStartSwitch(from, to, finish);
#if SC_COMPILER_FILC && defined(__GLIBC__)
    SC_FIBERS_ASSERT_RELEASE(from.platform.ownerThread == &fiberContextThreadIdentity);
    SC_FIBERS_ASSERT_RELEASE(to.platform.ownerThread == &fiberContextThreadIdentity);
    SC_FIBERS_ASSERT_RELEASE(to.platform.runtimeContext != nullptr);
    if (from.platform.runtimeContext == nullptr)
    {
        from.platform.runtimeContext = zfiber_context_new();
    }
    fiberContextStarting = &to;
    zfiber_context_swapcontext(static_cast<zfiber_context*>(from.platform.runtimeContext),
                               static_cast<zfiber_context*>(to.platform.runtimeContext));
    fiberContextStarting = nullptr;
#elif SC_COMPILER_FILC
    SC_FIBERS_ASSERT_RELEASE(false);
#elif SC_PLATFORM_WINDOWS
    from.platform.restoring = 0;
    RtlCaptureContext(&from.platform.context);
    if (from.platform.restoring == 0)
    {
        from.platform.restoring = 1;
#if defined(_M_ARM64)
        // RtlRestoreContext validates the destination SP against the current thread's stack bounds.
        auto& tib                = *reinterpret_cast<NT_TIB*>(NtCurrentTeb());
        from.platform.stackBase  = tib.StackBase;
        from.platform.stackLimit = tib.StackLimit;
        tib.StackBase            = to.platform.stackBase;
        tib.StackLimit           = to.platform.stackLimit;
#endif
        RtlRestoreContext(&to.platform.context, nullptr);
    }
    from.platform.restoring = 0;
#else
    SC_fiberContextSwitch(&from.platform, &to.platform);
#endif
    fiberContextFinishSwitch(from.asanFakeStack);
}
} // namespace SC

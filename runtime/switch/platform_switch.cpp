// platform.h for Horizon. Threads are newlib's pthreads, which libnx builds on
// the kernel's; there are no shared libraries to load.
#include "../platform.h"
#include "../log.h"

#include <switch.h>
#include <pthread.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>

extern "C" char _start[];   // the first byte of the program, from libnx's crt0

namespace
{
    // The thread mw2::Run runs on: on the Switch that is not the process's
    // first thread, whose stack is too small for the guest (main_switch.cpp).
    std::atomic<uint64_t> g_mainThread{ ~0ull };

    uint64_t CurrentThread()
    {
        u64 id = 0;
        svcGetThreadId(&id, CUR_THREAD_HANDLE);
        return id;
    }

    // An application has cores 0 to 2; the third is the system's.
    constexpr u32 kAllCores = 0b111;

    // Priorities: 0 is the highest an application may have, 0x3F the lowest.
    // The process's first thread runs at 0x2C.
    constexpr s32 kNormalPriority = 0x2C;
    // The title's threads: one under the runtime's. Horizon shares a core
    // between threads of one priority only at 0x3B; at any other, the first
    // keeps it until it waits. A title thread polling for the GPU would
    // otherwise sit on the core a texture reader or the recorder was woken
    // for, and the GPU it polls for would wait on that thread for ever.
    constexpr s32 kGuestPriority  = 0x2D;
    constexpr s32 kLowerPriority  = 0x30;
    constexpr s32 kIdlePriority   = 0x3B;
}

// Every thread libnx's pthread makes, std::thread's too, goes through here.
// Out of the box they run at 0x3B, the lowest there is, under a main thread at
// 0x2C, and on a 128 KB stack: enough for most, not for a shader compiler that
// recurses through a deep program. The stack is only changed where libnx is
// left to allocate it.
extern "C" Result __real_threadCreate(Thread* t, ThreadFunc entry, void* arg, void* stack_mem,
                                      size_t stack_sz, int prio, int cpuid);
extern "C" Result __wrap_threadCreate(Thread* t, ThreadFunc entry, void* arg, void* stack_mem,
                                      size_t stack_sz, int prio, int cpuid)
{
    constexpr size_t kLeast = 1u << 20;
    if (prio == 0x3B) prio = kNormalPriority;
    if (!stack_mem && stack_sz < kLeast) stack_sz = kLeast;
    return __real_threadCreate(t, entry, arg, stack_mem, stack_sz, prio, cpuid);
}

void platform::Initialise() { g_mainThread.store(CurrentThread(), std::memory_order_relaxed); }

uint32_t platform::ThreadId() { return uint32_t(CurrentThread()); }

bool platform::IsMainThread() { return CurrentThread() == g_mainThread.load(std::memory_order_relaxed); }

// The kernel keeps no name for a thread.
void platform::SetThreadName(const char*) {}

void platform::LowerThreadPriority() { svcSetThreadPriority(CUR_THREAD_HANDLE, kLowerPriority); }
void platform::IdleThreadPriority() { svcSetThreadPriority(CUR_THREAD_HANDLE, kIdlePriority); }
void platform::GuestThreadPriority() { svcSetThreadPriority(CUR_THREAD_HANDLE, kGuestPriority); }

// Three cores. The ring consumer, the one stage every frame passes through,
// has the last to itself as far as the others let it: they may still run
// there when it waits, which a mask that kept them off would waste. The
// title's threads are kept to the first two, which is where the system's own
// work lands least.
void platform::SetThreadAffinity(ThreadAffinityRole role, uint32_t thread)
{
    // Only the calling thread: Horizon names threads by handle, and a thread
    // id does not lead back to one.
    if (thread && thread != ThreadId()) return;
    s32 ideal = -1;   // unchanged
    u32 mask = kAllCores;
    switch (role)
    {
    case ThreadAffinityRole::PrimeCore:       ideal = 2; mask = 0b100; break;
    case ThreadAffinityRole::PerformanceCore: ideal = 0; mask = 0b011; break;
    case ThreadAffinityRole::WorkerCore:
    case ThreadAffinityRole::SpareCore:
    case ThreadAffinityRole::Default:         break;
    }
    if (ideal >= 0)
    {
        // The ideal core has to be in the mask at every step, the current one too.
        svcSetThreadCoreMask(CUR_THREAD_HANDLE, -1, kAllCores);
        svcSetThreadCoreMask(CUR_THREAD_HANDLE, ideal, mask);
    }
    else svcSetThreadCoreMask(CUR_THREAD_HANDLE, -1, mask);
}

uint32_t platform::CoreCount(ThreadAffinityRole role)
{
    switch (role)
    {
    case ThreadAffinityRole::PrimeCore:       return 1;
    case ThreadAffinityRole::PerformanceCore: return 2;
    case ThreadAffinityRole::WorkerCore:
    case ThreadAffinityRole::SpareCore:       return 3;
    case ThreadAffinityRole::Default:         return 0;
    }
    return 0;
}

// The frame-pointer chain, as offsets into the program: what
// `aarch64-none-elf-addr2line -e aw.elf` takes. The runtime is built with frame
// pointers; the recompiled code is not, so the chain may stop inside it.
void platform::PrintBacktrace(const char* why)
{
    std::fprintf(stderr, "[E] ---- %s ----\n", why ? why : "backtrace");
    const uintptr_t program = reinterpret_cast<uintptr_t>(_start);
    auto* frame = static_cast<uintptr_t*>(__builtin_frame_address(0));
    for (int depth = 0; frame && depth < 48; depth++)
    {
        if (reinterpret_cast<uintptr_t>(frame) & 0xF) break;
        const uintptr_t lr = frame[1];
        if (!lr) break;
        std::fprintf(stderr, "[E]   #%02d %016lx  aw+%lx\n", depth, (unsigned long)lr,
                     (unsigned long)(lr - program));
        auto* next = reinterpret_cast<uintptr_t*>(frame[0]);
        if (next <= frame) break;
        frame = next;
    }
    std::fflush(stderr);
}

// No thread clocks the report could read across threads, and no load figures.
uintptr_t platform::ThreadClock() { return 0; }
bool platform::ThreadTime(uintptr_t, uint64_t&) { return false; }
bool platform::ThreadReadyTime(uint32_t, uint64_t&) { return false; }
bool platform::ProcessorLoad(Load&) { return false; }

platform::Memory platform::MemoryState()
{
    Memory m;
    u64 total = 0, used = 0;
    if (R_SUCCEEDED(svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0)) &&
        R_SUCCEEDED(svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0)))
    {
        m.installed = m.usable = m.commitLimit = total;
        m.free = total > used ? total - used : 0;
        m.committed = m.processCommitted = m.processPeak = used;
    }
    return m;
}

namespace
{
    struct ThreadStart { void (*body)(void*); void* argument; };

    void* RunThread(void* raw)
    {
        ThreadStart start = *static_cast<ThreadStart*>(raw);
        delete static_cast<ThreadStart*>(raw);
        start.body(start.argument);
        return nullptr;
    }
}

extern "C" void horizon_CollectThreads(void);   // posix_switch.c

bool platform::StartThread(void (*body)(void*), void* argument, size_t stackBytes, const char*)
{
    pthread_attr_t attributes;
    if (pthread_attr_init(&attributes) != 0) return false;
    // libnx takes a stack in whole pages. Newlib passes on only the stack from
    // the attributes, never the detach state; the thread is detached below.
    if (stackBytes) pthread_attr_setstacksize(&attributes, (stackBytes + 0xFFF) & ~size_t(0xFFF));
    auto* start = new ThreadStart{ body, argument };
    pthread_t thread{};
    // The stacks of the threads that have ended go back first: a title that
    // ends a thread and starts the next (Bink, for each movie) otherwise asks
    // for 8 MB more while the last 8 MB are still held. Once more, after a
    // moment, if that was not enough: a thread that has returned may not have
    // finished exiting.
    horizon_CollectThreads();
    int made = pthread_create(&thread, &attributes, &RunThread, start);
    if (made != 0)
    {
        svcSleepThread(2000000);
        horizon_CollectThreads();
        made = pthread_create(&thread, &attributes, &RunThread, start);
    }
    pthread_attr_destroy(&attributes);
    if (made != 0)
    {
        delete start;
        LOGE("platform: a thread of %zu KB could not be started (%d)", stackBytes / 1024, made);
        return false;
    }
    pthread_detach(thread);
    return true;
}

void* platform::OpenLibrary(const char*) { return nullptr; }
void* platform::LoadedLibrary(const char*) { return nullptr; }
void* platform::Symbol(void*, const char*) { return nullptr; }

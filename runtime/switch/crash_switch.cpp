// crash.h for Horizon: the CPU exceptions exception_entry.S hands over, the
// thread registry the report reads, and the watchdog.
#include "../crash.h"
#include "horizon.h"
#include "../diagnostics.h"
#include "../guest_memory.h"
#include "../kernel/kernel.h"
#include "../log.h"
#include "../platform.h"
#include "../report.h"
#include <ppc_config.h>

#include <switch.h>

#include <malloc.h>

#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <mutex>
#include <string>
#include <thread>

extern "C" char _start[];
extern "C" char __start__[];
extern "C" char __end__[];

// gpu/vulkan/presenter.h, without the Vulkan headers beside <switch.h>.
namespace vk { uint64_t PresentedFrames(); }

namespace
{
    std::mutex g_threadsLock;
    std::deque<std::string> g_names;
    thread_local const char* t_name = nullptr;

    // The report goes to the log, which is stderr when MW2_LOG_FILE is set, and
    // to a file of its own beside it either way: without a log there is no
    // console to have printed it to.
    FILE* g_report = nullptr;

    void Line(const char* format, ...)
    {
        char text[512];
        va_list args;
        va_start(args, format);
        std::vsnprintf(text, sizeof text, format, args);
        va_end(args);
        std::fputs(text, stderr);
        if (g_report) std::fputs(text, g_report);
    }

    const char* Kind(uint32_t type, uint32_t esr)
    {
        switch (type)
        {
        case ThreadExceptionDesc_InstructionAbort: return "instruction abort";
        case ThreadExceptionDesc_MisalignedPC:     return "misaligned pc";
        case ThreadExceptionDesc_MisalignedSP:     return "misaligned sp";
        case ThreadExceptionDesc_SError:           return "SError";
        case ThreadExceptionDesc_BadSVC:           return "bad svc";
        case ThreadExceptionDesc_Trap:             return "trap";
        default: break;
        }
        switch (esr >> 26)
        {
        case 0x24: return "data abort";
        case 0x22: return "misaligned pc";
        case 0x26: return "misaligned sp";
        case 0x3C: return "brk (a guest trap: an assert inside the title fired)";
        case 0x00: return "undefined instruction";
        default:   return "exception";
        }
    }

    // What the program's address is as `addr2line -e aw.elf` wants it. crt0's
    // _start is the program's first byte and moves with it; __start__ and
    // __end__ are absolute in an NRO's link and do not, but they are still as
    // far apart as the program is long.
    uintptr_t Program(uintptr_t address)
    {
        const auto start = reinterpret_cast<uintptr_t>(_start);
        const auto size = reinterpret_cast<uintptr_t>(__end__) - reinterpret_cast<uintptr_t>(__start__);
        return address >= start && address - start < size ? address - start : 0;
    }

    // Whether 16 bytes at `address` can be read without faulting again here.
    bool Readable(uintptr_t address)
    {
        if (!address || (address & 7)) return false;
        MemoryInfo info{};
        u32 page = 0;
        if (R_FAILED(svcQueryMemory(&info, &page, address))) return false;
        return (info.perm & Perm_R) && address + 16 <= info.addr + info.size;
    }

    void Frame(int depth, uintptr_t address)
    {
        if (const uintptr_t offset = Program(address))
            Line("[E]   #%02d %016lx  aw+%lx\n", depth, (unsigned long)address, (unsigned long)offset);
        else
            Line("[E]   #%02d %016lx\n", depth, (unsigned long)address);
    }

    void Report(uint32_t type, const ThreadExceptionFrameA64& frame, const uint64_t* saved)
    {
        g_report = std::fopen("sdmc:/aw-nx/crash.txt", "w");
        const uint8_t* base = guest::Base();
        const auto far = static_cast<uintptr_t>(frame.far);
        Line("\n[E] ---- guest fault: %s (type %x, esr %08x) on thread \"%s\" ----\n", Kind(type, frame.esr),
             type, frame.esr, t_name ? t_name : "?");
        Line("[E] last step: %s\n", crash::LastStep());
        Line("[E] pc %016lx (aw+%lx)  lr %016lx (aw+%lx)  sp %016lx\n", (unsigned long)frame.elr_el1,
             (unsigned long)Program(frame.elr_el1), (unsigned long)frame.lr, (unsigned long)Program(frame.lr),
             (unsigned long)frame.sp);
        if ((frame.esr >> 26) == 0x24 || (frame.esr >> 26) == 0x20)
        {
            if (base && far >= uintptr_t(base) && far < uintptr_t(base) + 0x100000000ull)
                Line("[E] guest address %08lx (%s)\n", (unsigned long)(far - uintptr_t(base)),
                     (frame.esr & (1u << 6)) ? "write" : "read");
            else
                Line("[E] host address %016lx, outside the guest space (%s)\n", (unsigned long)far,
                     (frame.esr & (1u << 6)) ? "write" : "read");
        }
        for (int i = 0; i < 9; i++)
            Line("[E] x%-2d %016lx%s", i, (unsigned long)frame.cpu_gprs[i], (i % 3 == 2) ? "\n" : "  ");
        for (int i = 9; i <= 29; i++)
            Line("[E] x%-2d %016lx%s", i, (unsigned long)saved[i - 9], (i % 3 == 2) ? "\n" : "  ");
        Line("\n[E] ---- backtrace ----\n");
        Frame(0, frame.elr_el1);
        Frame(1, frame.lr);
        uintptr_t fp = saved[29 - 9];
        for (int depth = 2; depth < 40 && Readable(fp); depth++)
        {
            const auto* record = reinterpret_cast<const uintptr_t*>(fp);
            if (!record[1]) break;
            Frame(depth, record[1]);
            if (record[0] <= fp) break;
            fp = record[0];
        }
        std::fflush(stderr);
        if (g_report) { std::fclose(g_report); g_report = nullptr; }
    }

    void Watchdog(unsigned seconds)
    {
        std::this_thread::sleep_for(std::chrono::seconds(seconds));
        LOGE("watchdog: %u seconds are up", seconds);
        kernel::ReportWaits();
        crash::OnFault();
        std::exit(5);
    }
}

// From exception_entry.S, on its own stack, on the thread that faulted. True:
// go on from the frame.
extern "C" bool aw_nx_exception(uint32_t type, ThreadExceptionFrameA64* frame, const uint64_t* saved)
{
    const uint32_t ec = frame->esr >> 26;
    const uint32_t status = frame->esr & 0x3F;
    // A translation fault -- nothing mapped there -- inside the guest's space:
    // the guest touching a page for the first time.
    if (ec == 0x24 && status >= 0x04 && status <= 0x07 &&
        guest::CommitOnTouch(reinterpret_cast<const void*>(frame->far)))
        return true;

    Report(type, *frame, saved);
    crash::OnFault();
    return false;
}

void crash::Install()
{
    if (const unsigned seconds = unsigned(diag::Number("MW2_WATCHDOG")))
    {
        LOGI("watchdog armed for %u seconds", seconds);
        std::thread(Watchdog, seconds).detach();
    }
    // MW2_HEARTBEAT=<ms>: a line that often, so a process that vanishes
    // without a word can at least be timed against what it was doing.
    if (const unsigned ms = unsigned(diag::Number("MW2_HEARTBEAT")))
    {
        std::thread([ms] {
            uint64_t lastPresented = 0;
            for (unsigned beat = 1;; beat++)
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(ms));
                u64 used = 0;
                svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
                const uint64_t presented = vk::PresentedFrames();
                LOGI("heartbeat %u: %.1f fps, %llu MB in use, last step %s", beat,
                     double(presented - lastPresented) * 1000.0 / ms, (unsigned long long)(used >> 20),
                     crash::LastStep());
                lastPresented = presented;
            }
        }).detach();
    }
    // MW2_FAULT_TEST=1: a write to a null page, to see the report arrive.
    if (diag::Flag("MW2_FAULT_TEST"))
    {
        LOGW("fault test: writing to address 0x10");
        *reinterpret_cast<volatile uint32_t*>(uintptr_t(0x10)) = 1;
    }
}

void crash::RegisterThread(const char* name)
{
    report::ThreadStarted(name);
    std::lock_guard g(g_threadsLock);
    t_name = g_names.emplace_back(name).c_str();
}

const char* crash::CurrentThreadName() { return t_name; }
void crash::UnregisterThread() { report::ThreadEnded(); }

void crash::DumpAllThreads(const char* reason)
{
    if (reason) std::fprintf(stderr, "\n[E] ==== HANG / THREAD DUMP: %s ====\n", reason);
    platform::PrintBacktrace("caller thread backtrace");
}

void crash::StartHangMonitor() {}
void crash::StopHangMonitor() {}

// How the process is leaving, written before it does: an exit nobody logged
// otherwise looks, from the outside, exactly like a crash. The first caller
// writes it; the frame-pointer chain is the caller's.
extern "C" void aw_nx_report_exit(const char* how, int code)
{
    static std::atomic<bool> once{ false };
    if (once.exchange(true)) return;
    std::fflush(stderr);
    g_report = std::fopen("sdmc:/aw-nx/exit.txt", "w");
    Line("\n[E] ---- %s (%d) on thread \"%s\" ----\n", how, code, t_name ? t_name : "?");
    Line("[E] last step: %s\n", crash::LastStep());
    u64 total = 0, used = 0;
    svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
    struct mallinfo heap = mallinfo();
    Line("[E] process memory %llu of %llu MB; heap arena %zu MB, %zu MB of it free\n",
         (unsigned long long)(used >> 20), (unsigned long long)(total >> 20), size_t(heap.arena) >> 20,
         size_t(heap.fordblks) >> 20);
    auto fp = reinterpret_cast<uintptr_t>(__builtin_frame_address(0));
    for (int depth = 0; depth < 40 && Readable(fp); depth++)
    {
        const auto* record = reinterpret_cast<const uintptr_t*>(fp);
        if (!record[1]) break;
        Frame(depth, record[1]);
        if (record[0] <= fp) break;
        fp = record[0];
    }
    std::fflush(stderr);
    if (g_report) { std::fclose(g_report); g_report = nullptr; }
    horizon::RestoreClocks();
}

// libnx's own fatal path: a service it could not start, a heap it could not get.
extern "C" [[noreturn]] void __real_diagAbortWithResult(Result);
extern "C" [[noreturn]] void __wrap_diagAbortWithResult(Result rc)
{
    char how[64];
    std::snprintf(how, sizeof how, "libnx aborted with result %08X", rc);
    aw_nx_report_exit(how, int(rc));
    __real_diagAbortWithResult(rc);
}

// The two ways out the kernel offers a program, for whatever calls them
// directly rather than through exit() or abort().
extern "C" Result __real_svcBreak(u32 reason, uintptr_t address, uintptr_t size);
extern "C" Result __wrap_svcBreak(u32 reason, uintptr_t address, uintptr_t size)
{
    // Bit 31 marks a notification for a debugger; the program goes on after it.
    if (!(reason & 0x80000000u))
    {
        uint32_t result = 0;
        if (address && size >= sizeof result && Readable(address & ~uintptr_t(7)))
            result = *reinterpret_cast<const uint32_t*>(address);
        char how[80];
        std::snprintf(how, sizeof how, "svcBreak (reason %X, result %08X)", reason, result);
        aw_nx_report_exit(how, int(reason));
    }
    return __real_svcBreak(reason, address, size);
}

extern "C" [[noreturn]] void __real_svcExitProcess(void);
extern "C" [[noreturn]] void __wrap_svcExitProcess(void)
{
    aw_nx_report_exit("svcExitProcess", 0);
    __real_svcExitProcess();
}

extern "C" [[noreturn]] void MW2ReportBadIndirectCall(unsigned int guestAddress)
{
    std::fprintf(stderr, "\n[E] ---- indirect call to %08X has no recompiled function ----\n", guestAddress);
    if (guestAddress == 0)
        std::fprintf(stderr, "[E] target is null: the guest read a function pointer that was never written\n");
    else if (guestAddress < PPC_CODE_BASE || guestAddress >= PPC_CODE_BASE + PPC_CODE_SIZE)
        std::fprintf(stderr, "[E] target is outside the recompiled code range\n");
    else
        std::fprintf(stderr, "[E] target is inside the code range but was not identified as a function start\n");
    platform::PrintBacktrace("indirect call backtrace");
    crash::OnFault();
    std::exit(4);
}

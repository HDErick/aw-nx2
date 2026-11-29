// guest_memory.h for Horizon.
//
// Linux maps the 4 GB space read/write at once and backs a page the first time
// it is touched. Horizon has nothing like it for an application: memory is the
// heap, and the heap is wherever the kernel put it. What it does have is the
// pair of calls a loader uses to place a module -- svcMapProcessCodeMemory, which
// gives a run of heap pages a second address in the alias region, and
// svcMapProcessMemory, which maps those pages again at an address of our
// choosing. So the space is reserved (in libnx's bookkeeping; the kernel sees it
// as free), and a range is committed by allocating its pages from the heap,
// aliasing them, and mapping the alias where the guest expects it. The physical
// bank is mapped twice from the one alias: the 0xA0000000 and 0xC0000000
// windows are the same memory, as guest_memory.h requires.
//
// The image, the function table, the heap and the bank are committed at once:
// the file system and the GPU reach guest memory through the kernel, which
// fails a request into an unmapped page rather than faulting. Anything else the
// guest touches -- a null pointer's page, a stray stack -- is committed by the
// exception handler (crash_switch.cpp) in 2 MB pieces, zeroed, as on Linux.
//
// kyokoxdev/mw2nx did this first for Modern Warfare 2 on the Switch; the shape
// of it, the process handle's in particular, follows that port.
#include "../guest_memory.h"
#include "../hang_marks.h"
#include "../log.h"
#include <ppc_config.h>

#include <switch.h>
#include <malloc.h>

#include <atomic>
#include <cstring>
#include <initializer_list>

namespace
{
    constexpr uint64_t kSpace = 0x100000000ull;
    constexpr uint32_t kChunk = 0x200000;
    constexpr uint32_t kChunks = uint32_t(kSpace / kChunk);

    uint8_t* g_base = nullptr;
    Handle g_process = INVALID_HANDLE;

    // Per 2 MB of the space: what has been mapped there. A range is only ever
    // mapped whole chunks at a time, so a chunk is either all there or not at all.
    enum : uint8_t { kUnmapped, kMapping, kMapped };
    std::atomic<uint8_t> g_chunks[kChunks];

    constexpr uint32_t AlignDown(uint64_t value) { return uint32_t(value & ~uint64_t(kChunk - 1)); }
    constexpr uint64_t AlignUp(uint64_t value) { return (value + kChunk - 1) & ~uint64_t(kChunk - 1); }
    // A host address rounded up to a chunk. A 2 MB block of the space whose
    // address and memory are both 2 MB-aligned is mapped by the kernel with one
    // page-table entry instead of 512 4 KB ones, and the processor's TLB then
    // covers the guest's few hundred megabytes in use instead of missing every
    // few megabytes: a miss costs as much as the memory access itself on these
    // cores (100 to 170 ns). So the space, each range's heap backing and its
    // alias all start on a chunk. Before, the space and the aliases were found
    // with virtmem's guard, which is no alignment, and the backings were
    // aligned to a page: every access went through 4 KB pages.
    void* AlignedChunk(void* at)
    {
        return at ? reinterpret_cast<void*>((uintptr_t(at) + kChunk - 1) & ~uintptr_t(kChunk - 1)) : nullptr;
    }

    // A real handle to this process: the code-memory calls refuse the
    // CUR_PROCESS_HANDLE pseudo-handle. hbloader passes one; anything else that
    // starts us may not, and then the kernel can be asked to make one -- a
    // copy handle sent through a session converts the pseudo-handle into a real
    // one on the receiving side, which can be this process too.
    void ReceiveHandle(void* raw)
    {
        auto* server = static_cast<Handle*>(raw);
        // An empty request in the TLS marks it as the receive buffer.
        hipcMakeRequestInline(armGetTls());
        s32 index = -1;
        Handle received = INVALID_HANDLE;
        if (R_SUCCEEDED(svcReplyAndReceive(&index, server, 1, INVALID_HANDLE, 2'000'000'000ull)))
        {
            const HipcParsedRequest request = hipcParseRequest(armGetTls());
            if (request.meta.num_copy_handles >= 1) received = request.data.copy_handles[0];
        }
        svcCloseHandle(*server);
        *server = received;
    }

    Handle OwnProcessHandle()
    {
        const Handle given = envGetOwnProcessHandle();
        if (given != INVALID_HANDLE) return given;

        Handle server = INVALID_HANDLE, client = INVALID_HANDLE;
        if (R_FAILED(svcCreateSession(&server, &client, false, 0))) return INVALID_HANDLE;
        Thread helper;
        if (R_FAILED(threadCreate(&helper, ReceiveHandle, &server, nullptr, 0x4000, 0x20, -2)) ||
            R_FAILED(threadStart(&helper)))
        {
            svcCloseHandle(server);
            svcCloseHandle(client);
            return INVALID_HANDLE;
        }
        HipcRequest request = hipcMakeRequestInline(armGetTls(), .num_copy_handles = 1);
        request.copy_handles[0] = CUR_PROCESS_HANDLE;
        // The other side closes without replying; the send's result says nothing.
        svcSendSyncRequest(client);
        threadWaitForExit(&helper);
        threadClose(&helper);
        svcCloseHandle(client);
        return server;
    }

    // Backs [start, start + size) with zeroed heap pages and maps them at
    // each view, start among them. Whole chunks only.
    bool MapRange(uint32_t start, uint32_t size, std::initializer_list<uint32_t> views)
    {
        void* backing = memalign(kChunk, size);
        if (!backing)
        {
            LOGE("guest memory: no %u MB in the heap for %08X", size >> 20, start);
            return false;
        }
        // The heap may have had it before; the guest expects fresh memory.
        std::memset(backing, 0, size);

        virtmemLock();
        // A chunk more than the range, so it can start on a chunk inside it.
        void* alias = AlignedChunk(virtmemFindCodeMemory(size + kChunk, 0x1000));
        Result rc = alias ? svcMapProcessCodeMemory(g_process, uintptr_t(alias), uintptr_t(backing), size)
                          : MAKERESULT(Module_Libnx, LibnxError_OutOfMemory);
        virtmemUnlock();
        if (R_FAILED(rc))
        {
            LOGE("guest memory: aliasing %08X (%u MB) failed (%08X)", start, size >> 20, rc);
            free(backing);
            return false;
        }
        rc = svcSetProcessMemoryPermission(g_process, uintptr_t(alias), size, Perm_Rw);
        for (uint32_t view : views)
        {
            if (R_FAILED(rc)) break;
            rc = svcMapProcessMemory(g_base + view, g_process, uintptr_t(alias), size);
        }
        if (R_FAILED(rc))
        {
            // Leaves what was mapped: the process is not going on without it.
            LOGE("guest memory: mapping %08X (%u MB) failed (%08X)", start, size >> 20, rc);
            return false;
        }
        return true;
    }

    // Claims the chunks of a range nobody has mapped. False if some were
    // mapped already, or are being mapped -- then the range is not ours to map
    // whole, and the caller goes chunk by chunk.
    bool ClaimAll(uint32_t first, uint32_t count)
    {
        for (uint32_t i = 0; i < count; i++)
        {
            uint8_t expected = kUnmapped;
            if (!g_chunks[first + i].compare_exchange_strong(expected, kMapping, std::memory_order_acq_rel))
            {
                while (i--) g_chunks[first + i].store(kUnmapped, std::memory_order_release);
                return false;
            }
        }
        return true;
    }

    void Settle(uint32_t first, uint32_t count, bool mapped)
    {
        for (uint32_t i = 0; i < count; i++)
            g_chunks[first + i].store(mapped ? kMapped : kUnmapped, std::memory_order_release);
    }

    // One chunk, wherever another thread may be at the same time.
    bool EnsureChunk(uint32_t index)
    {
        for (;;)
        {
            uint8_t state = g_chunks[index].load(std::memory_order_acquire);
            if (state == kMapped) return true;
            if (state == kUnmapped)
            {
                if (!g_chunks[index].compare_exchange_strong(state, kMapping, std::memory_order_acq_rel)) continue;
                const bool ok = MapRange(index * kChunk, kChunk, { index * kChunk });
                Settle(index, 1, ok);
                return ok;
            }
            svcSleepThread(0);   // another thread is mapping it
        }
    }
}

uint8_t* guest::Base() { return g_base; }

extern "C" uint8_t* mw2_guest_base() { return g_base; }

bool guest::Commit(uint32_t address, uint32_t size)
{
    if (!g_base || !size) return false;
    const uint32_t start = AlignDown(address);
    const uint64_t end = AlignUp(uint64_t(address) + size);
    if (end > kSpace) return false;
    const uint32_t first = start / kChunk, count = uint32_t((end - start) / kChunk);
    hang::g_commits.fetch_add(1, std::memory_order_relaxed);
    hang::g_committing.store(start | 1, std::memory_order_relaxed);
    struct Done { ~Done() { hang::g_committing.store(0, std::memory_order_relaxed); } } done;
    if (ClaimAll(first, count))
    {
        const bool ok = MapRange(start, uint32_t(end - start), { start });
        Settle(first, count, ok);
        return ok;
    }
    for (uint32_t i = 0; i < count; i++)
        if (!EnsureChunk(first + i)) return false;
    return true;
}

bool guest::CommitOnTouch(const void* hostAddress)
{
    const auto* at = static_cast<const uint8_t*>(hostAddress);
    if (!g_base || at < g_base || at >= g_base + kSpace) return false;
    const uint32_t index = uint32_t(uint64_t(at - g_base) / kChunk);
    const uint32_t address = uint32_t(at - g_base);
    hang::g_touches.fetch_add(1, std::memory_order_relaxed);
    hang::g_lastTouch.store(address, std::memory_order_relaxed);
    hang::g_touching.store(address | 1, std::memory_order_relaxed);
    const bool ok = EnsureChunk(index);
    hang::g_touching.store(0, std::memory_order_relaxed);
    return ok;
}

uint8_t* guest::Initialise()
{
    if (g_base) return g_base;

    g_process = OwnProcessHandle();
    if (g_process == INVALID_HANDLE)
    {
        LOGE("guest memory: no handle to this process; the space cannot be mapped");
        return nullptr;
    }

    virtmemLock();
    void* space = AlignedChunk(virtmemFindAslr(kSpace + kChunk, 0x1000));
    VirtmemReservation* reservation = space ? virtmemAddReservation(space, kSpace) : nullptr;
    virtmemUnlock();
    if (!reservation)
    {
        LOGE("guest memory: could not reserve 4 GB of address space");
        return nullptr;
    }
    g_base = static_cast<uint8_t*>(space);
    LOGI("guest base %p, on 2 MB blocks", g_base);

    const uint32_t image = uint32_t(PPC_IMAGE_BASE);
    const uint32_t tableBase = uint32_t(PPC_IMAGE_BASE + PPC_IMAGE_SIZE);
    const uint32_t tableEnd = uint32_t(tableBase + uint64_t(PPC_CODE_SIZE) * 2);
    const uint32_t bank = kPhysicalEnd - kPhysicalBase;

    // The image and its table share a chunk at the seam: one range.
    bool ok = Commit(image, tableEnd - image) && Commit(kHeapBase, kHeapEnd - kHeapBase);
    if (ok)
    {
        const uint32_t first = kPhysicalBase / kChunk, count = bank / kChunk;
        ok = ClaimAll(first, count) && ClaimAll(kApertureBase / kChunk, count);
        ok = ok && MapRange(kPhysicalBase, bank, { kPhysicalBase, kApertureBase });
        Settle(first, count, ok);
        Settle(kApertureBase / kChunk, count, ok);
    }
    if (!ok)
    {
        LOGE("guest memory: committing the guest's regions failed");
        g_base = nullptr;
        return nullptr;
    }
    // MW2_COMMIT=<first>-<end>[,...] (guest addresses, hexadecimal): ranges committed now rather
    // than by the exception handler at their first touch. For an emulator that does not hand a
    // program its own faults (Ryujinx: tools/switch/loop.sh emu sets it); the console needs none.
    if (const char* ranges = std::getenv("MW2_COMMIT"))
    {
        while (*ranges)
        {
            char* end = nullptr;
            const uint64_t first = std::strtoull(ranges, &end, 16);
            if (end == ranges || *end != '-') break;
            const uint64_t last = std::strtoull(end + 1, &end, 16);
            uint32_t chunks = 0;
            for (uint64_t at = AlignDown(first); at < last && at < kSpace; at += kChunk)
                chunks += CommitOnTouch(g_base + at) ? 1 : 0;
            LOGI("guest memory: MW2_COMMIT committed %u blocks of %08llX..%08llX", chunks,
                 (unsigned long long)first, (unsigned long long)last);
            ranges = *end == ',' ? end + 1 : end;
            if (*end != ',' ) break;
        }
    }

    u64 total = 0, used = 0;
    svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
    LOGI("  image      %08X..%08X  (%.1f MB)", image, tableBase, PPC_IMAGE_SIZE / 1048576.0);
    LOGI("  func table %08X..%08X  (%.1f MB)", tableBase, tableEnd, (tableEnd - tableBase) / 1048576.0);
    LOGI("  heap       %08X..%08X  (%u MB)", kHeapBase, kHeapEnd, (kHeapEnd - kHeapBase) >> 20);
    LOGI("  physical   %08X..%08X  (%u MB, again at %08X)", kPhysicalBase, kPhysicalEnd, bank >> 20, kApertureBase);
    LOGI("  process memory %llu of %llu MB in use", (unsigned long long)(used >> 20), (unsigned long long)(total >> 20));
    return g_base;
}

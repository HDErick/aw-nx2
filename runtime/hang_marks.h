#pragma once
// Where the GPU's two busiest threads are, for a hang report: a name set on the
// way into anything that can block and put back on the way out.
#include <atomic>
#include <cstdint>

namespace hang
{
    enum Who { kConsumer, kRecorder, kWhoCount };
    inline std::atomic<const char*> g_at[kWhoCount];

    struct At
    {
        Who who;
        const char* was;
        At(Who w, const char* stage) : who(w), was(g_at[w].load(std::memory_order_relaxed))
        {
            g_at[w].store(stage, std::memory_order_relaxed);
        }
        ~At() { g_at[who].store(was, std::memory_order_relaxed); }
        At(const At&) = delete;
        At& operator=(const At&) = delete;
    };

    inline void Set(Who w, const char* stage) { g_at[w].store(stage, std::memory_order_relaxed); }
    inline const char* Where(Who w)
    {
        const char* stage = g_at[w].load(std::memory_order_relaxed);
        return stage ? stage : "-";
    }

    // The texture readers' fork and join, mirrored: the batch's counters and,
    // for the consumer (0) and each reader (1..), jobs taken and finished and
    // where it is.
    inline constexpr int kPoolSlots = 9;
    struct Pool
    {
        std::atomic<uint32_t> count{ 0 }, next{ 0 }, finished{ 0 }, batches{ 0 }, slots{ 1 };
        std::atomic<uint32_t> taken[kPoolSlots]{}, done[kPoolSlots]{};
        std::atomic<const char*> at[kPoolSlots]{};
    };
    inline Pool g_pool;

    // Guest memory committed on first touch, by the exception handler, and by
    // a call: how often, the last address, and an address being mapped now (0
    // when none).
    inline std::atomic<uint64_t> g_touches{ 0 }, g_commits{ 0 };
    inline std::atomic<uint32_t> g_lastTouch{ 0 }, g_touching{ 0 }, g_committing{ 0 };
    // The readers' mutex word, for its owner's handle in a hang report.
    inline std::atomic<const volatile uint32_t*> g_poolLock{ nullptr };
}

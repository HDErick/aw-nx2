// The ring consumer's throughput levers, in one place: MW2_TEXTURE_KEEP
// (vulkan/texture_answer.h) and MW2_REPLAY_LEAN (command_processor.cpp), each
// off unless its key says on.
//
// They are read here once at the start of a batch, not where they are used,
// for two reasons. The runtime loads its environment file after static
// initialisation, so a `static const` read in a static initialiser sees
// nothing. And MW2_LEVER_ALTERNATE=<seconds> can then move all of them
// together while the title runs: the consumer flips them between two batches,
// never inside one, and every decision a lever takes is made from what is in
// front of it at that moment (a texture answer is judged by its own epoch and
// segment, the replay's books are rebuilt at the start of a batch), so no
// state outlives a flip in a form the other arm would read wrongly. It exists
// to measure the levers against each other inside one launch, where launches
// differ by as much as the levers gain (31.2 to 36.8 fps with all off).
#pragma once

#include "lever_alternator.h"
#include "../env.h"
#include "../log.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>

namespace gpu::levers
{
    struct Values
    {
        std::atomic<bool> textureKeep{ false };
        std::atomic<bool> replayLean{ false };
        std::atomic<bool> indexCache{ false };
        // Counts the flips of MW2_LEVER_ALTERNATE, so a reader can tell a window ended.
        std::atomic<uint32_t> flips{ 0 };
        std::atomic<bool> alternating{ false };
        std::atomic<bool> on{ false };
    };

    inline Values g_values;

    inline bool TextureKeep() { return g_values.textureKeep.load(std::memory_order_relaxed); }
    inline bool ReplayLean() { return g_values.replayLean.load(std::memory_order_relaxed); }
    inline uint32_t Flips() { return g_values.flips.load(std::memory_order_relaxed); }
    inline bool Alternating() { return g_values.alternating.load(std::memory_order_relaxed); }
    // Which arm the alternation is on: all levers on.
    inline bool ArmOn() { return g_values.on.load(std::memory_order_relaxed); }
    inline bool IndexCache() { return g_values.indexCache.load(std::memory_order_relaxed); }

    // MW2_LEVER_ALTERNATE_INDEX=1: the alternation moves the index cache
    // (MW2_INDEX_CACHE, renderer_indexcache.cpp) alone, and the two levers
    // above stay as their own keys say. Read at the start of the renderer,
    // before the first batch, as the cache's buffer is made there.
    inline bool IndexAlternate()
    {
        static const bool on = env::Number("MW2_LEVER_ALTERNATE") > 0 && env::Flag("MW2_LEVER_ALTERNATE_INDEX");
        return on;
    }

    inline void Set(bool on)
    {
        g_values.on.store(on, std::memory_order_relaxed);
        if (IndexAlternate())
        {
            g_values.indexCache.store(on, std::memory_order_relaxed);
            return;
        }
        g_values.textureKeep.store(on, std::memory_order_relaxed);
        g_values.replayLean.store(on, std::memory_order_relaxed);
    }

    // The start of a batch of the ring (gpu::detail::ExecuteRing), on the consumer.
    inline void BatchStart()
    {
        static bool read = false;
        static Alternator alternator;
        if (!read)
        {
            read = true;
            const auto flag = [](const char* key) { return env::Text(key) && env::Flag(key); };
            g_values.textureKeep.store(flag("MW2_TEXTURE_KEEP"), std::memory_order_relaxed);
            g_values.replayLean.store(flag("MW2_REPLAY_LEAN"), std::memory_order_relaxed);
            if (const char* text = env::Text("MW2_LEVER_ALTERNATE"))
            {
                alternator.period = std::atof(text);
                if (alternator.period > 0.0)
                {
                    g_values.alternating.store(true, std::memory_order_relaxed);
                    Set(false);
                    LOGI("levers: MW2_LEVER_ALTERNATE=%.1f: %s off, then on, and so on every %.1f s"
                         " (the keys of the levers it moves are not read)",
                         alternator.period, IndexAlternate() ? "the index cache" : "texture keep and lean replay",
                         alternator.period);
                }
            }
            if (!Alternating())
                LOGI("levers: texture keep %d, lean replay %d", int(TextureKeep()), int(ReplayLean()));
        }
        if (!Alternating()) return;
        const double now = std::chrono::duration<double>(
                               std::chrono::steady_clock::now().time_since_epoch()).count();
        if (!alternator.Step(now)) return;
        Set(alternator.on);
        g_values.flips.fetch_add(1, std::memory_order_relaxed);
        LOGI("levers: all %s", alternator.on ? "on" : "off");
    }
}

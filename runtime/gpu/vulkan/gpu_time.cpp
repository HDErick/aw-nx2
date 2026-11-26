#include "gpu_time.h"
#include "pipeline.h"
#include "../../env.h"
#include "../../log.h"
#include "../../report.h"

#include <atomic>
#include <chrono>
#include <mutex>
#include <vector>

#ifdef MW2_HAVE_VULKAN

namespace
{
    // Pairs of queries, one a submission, taken in turn. A frame is a few
    // submissions and they are collected every frame, so the ring is never
    // close to full; a submission that finds it full goes untimed.
    constexpr uint32_t kPairs = 64;

    struct State
    {
        std::atomic<bool> on{ false };
        VkDevice device = VK_NULL_HANDLE;
        VkQueryPool pool = VK_NULL_HANDLE;
        VkCommandPool commands = VK_NULL_HANDLE;
        // Recorded once: the first resets its pair and stamps the start, the
        // second stamps the end.
        VkCommandBuffer begins[kPairs]{}, ends[kPairs]{};
        double nanosecondsPerTick = 1.0;
        uint64_t mask = ~0ull;            // the bits of a timestamp that count
        std::mutex lock;
        uint64_t taken = 0;               // pairs handed to submissions, under the lock
        std::atomic<uint64_t> collected{ 0 };
        std::atomic<bool> live[kPairs]{}; // false for a submission the queue refused
        // A pair's results from its last round stay readable until the GPU
        // reaches its reset; seeing them again is "not written yet".
        uint64_t seen[kPairs][2]{};
        // Each pair's submitter, written as it is taken, and the busy ticks
        // counted for each (Collect's thread only).
        uint8_t source[kPairs]{};
        uint64_t bySource[uint32_t(vk::gpu_time::Source::kCount)]{};
        uint64_t lastEnd = 0;
        bool anyEnd = false;
        // Pairs whose stamps never came or were no span of time, how often
        // the chip's clock was found behind where it had been, and
        // submissions that found every pair taken.
        uint64_t dropped = 0, steppedBack = 0;
        std::atomic<uint64_t> untimed{ 0 };
        std::atomic<uint64_t> busyNanoseconds{ 0 };
        std::vector<VkCommandBuffer> batch;   // under the queue's lock
        // MW2_GPU_TIMELINE: the CPU's clock around each pair's vkQueueSubmit,
        // and the burst being logged (Collect's thread only).
        uint64_t submitNs[kPairs]{}, submittedNs[kPairs]{};
        uint64_t timelineEvery = 0, timelineLeft = 0, timelineSeen = 0;
        uint64_t timelineGpu0 = 0, timelineCpu0 = 0, timelineLastEnd = 0;
    } g;

    // Whether timestamp `a` is before `b`, both read through the mask: they
    // are never half the counter's range apart.
    bool Before(uint64_t a, uint64_t b) { return ((b - a) & g.mask) - 1 < (g.mask >> 1); }

    uint64_t CpuNs()
    {
        return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                            std::chrono::steady_clock::now().time_since_epoch()).count());
    }

    // A burst of consecutive submissions every MW2_GPU_TIMELINE of them: what
    // each was, when the CPU handed it over, and when the chip ran it. The
    // two clocks are not related, so the chip's times are from the burst's
    // first start and the CPU's from its first submission; a start that
    // falls behind its submission is the chip busy with, or held by, what
    // was ahead of it in the queue.
    void Timeline(uint32_t pair, uint64_t start, uint64_t end)
    {
        if (!g.timelineEvery) return;
        if (!g.timelineLeft)
        {
            if (++g.timelineSeen % g.timelineEvery) return;
            g.timelineLeft = 16;
            g.timelineGpu0 = start;
            g.timelineCpu0 = g.submitNs[pair];
            g.timelineLastEnd = start;
        }
        g.timelineLeft--;
        const double tick = g.nanosecondsPerTick / 1e6;
        const double idle = Before(g.timelineLastEnd, start) ? double((start - g.timelineLastEnd) & g.mask) * tick : 0.0;
        LOGI("gpu timeline: %s submitted at +%.1f ms (%.2f ms in vkQueueSubmit), ran +%.1f ms for %.1f ms,"
             " %.1f ms idle before it",
             g.source[pair] == uint8_t(vk::gpu_time::Source::kFrame) ? "frame" : "copy ",
             double(g.submitNs[pair] - g.timelineCpu0) / 1e6,
             double(g.submittedNs[pair] - g.submitNs[pair]) / 1e6,
             double((start - g.timelineGpu0) & g.mask) * tick, double((end - start) & g.mask) * tick, idle);
        if (Before(g.timelineLastEnd, end)) g.timelineLastEnd = end;
    }
}

void vk::gpu_time::Start(VkPhysicalDevice physical, VkDevice device, VkQueue queue, uint32_t family, bool wanted)
{
    if (!report::On() && !wanted) return;
    uint32_t families = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(physical, &families, nullptr);
    std::vector<VkQueueFamilyProperties> properties(families);
    vkGetPhysicalDeviceQueueFamilyProperties(physical, &families, properties.data());
    VkPhysicalDeviceProperties limits{};
    vkGetPhysicalDeviceProperties(physical, &limits);
    const uint32_t bits = family < families ? properties[family].timestampValidBits : 0;
    if (!bits || limits.limits.timestampPeriod <= 0.0f)
    {
        LOGI("report: the graphics chip does not keep time on its queue; its busy time is not known");
        return;
    }
    g.device = device;
    g.mask = bits >= 64 ? ~0ull : (1ull << bits) - 1;
    g.nanosecondsPerTick = vk::gpu_time::NanosecondsPerTick(limits.limits);

    VkQueryPoolCreateInfo queries{ VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO };
    queries.queryType = VK_QUERY_TYPE_TIMESTAMP;
    queries.queryCount = 2 * kPairs;
    VkCommandPoolCreateInfo pool{ VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
    pool.queueFamilyIndex = family;
    if (vkCreateQueryPool(device, &queries, nullptr, &g.pool) != VK_SUCCESS ||
        vkCreateCommandPool(device, &pool, nullptr, &g.commands) != VK_SUCCESS)
    {
        Stop();
        return;
    }
    VkCommandBufferAllocateInfo allocate{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
    allocate.commandPool = g.commands;
    allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocate.commandBufferCount = kPairs;
    VkCommandBuffer reset = VK_NULL_HANDLE;
    if (vkAllocateCommandBuffers(device, &allocate, g.begins) != VK_SUCCESS ||
        vkAllocateCommandBuffers(device, &allocate, g.ends) != VK_SUCCESS ||
        (allocate.commandBufferCount = 1, vkAllocateCommandBuffers(device, &allocate, &reset)) != VK_SUCCESS)
    {
        Stop();
        return;
    }
    // Resubmitted every kPairs submissions, by when the last round is done.
    VkCommandBufferBeginInfo begin{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    begin.flags = VK_COMMAND_BUFFER_USAGE_SIMULTANEOUS_USE_BIT;
    for (uint32_t pair = 0; pair < kPairs; pair++)
    {
        vkBeginCommandBuffer(g.begins[pair], &begin);
        vkCmdResetQueryPool(g.begins[pair], g.pool, 2 * pair, 2);
        vkCmdWriteTimestamp(g.begins[pair], VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, g.pool, 2 * pair);
        vkEndCommandBuffer(g.begins[pair]);
        vkBeginCommandBuffer(g.ends[pair], &begin);
        vkCmdWriteTimestamp(g.ends[pair], VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, g.pool, 2 * pair + 1);
        vkEndCommandBuffer(g.ends[pair]);
    }
    // Every query starts reset, so a pair not yet written reads as unavailable.
    VkCommandBufferBeginInfo once{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    once.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(reset, &once);
    vkCmdResetQueryPool(reset, g.pool, 0, 2 * kPairs);
    vkEndCommandBuffer(reset);
    VkSubmitInfo submit{ VK_STRUCTURE_TYPE_SUBMIT_INFO };
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &reset;
    bool done;
    {
        std::lock_guard lock(vk::pipeline::QueueMutex());
        done = vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE) == VK_SUCCESS && vkQueueWaitIdle(queue) == VK_SUCCESS;
    }
    if (!done)
    {
        Stop();
        return;
    }
    vkFreeCommandBuffers(device, g.commands, 1, &reset);
    g.timelineEvery = env::Number("MW2_GPU_TIMELINE", 0);
    g.on.store(true, std::memory_order_release);
}

void vk::gpu_time::Stop()
{
    if (g.on.load(std::memory_order_acquire) && report::On())
    {
        Collect();
        static const char* const kNames[] = { "the renderer's frames", "copies to the screen" };
        const double total = double(g.bySource[0] + g.bySource[1]);
        for (uint32_t s = 0; s < uint32_t(Source::kCount); s++)
            if (total > 0)
                LOGI("report: the graphics chip's busy time: %4.1f%% %s (%.0f ms)",
                     100.0 * double(g.bySource[s]) / total, kNames[s],
                     double(g.bySource[s]) * g.nanosecondsPerTick / 1e6);
        if (g.dropped || g.steppedBack || g.untimed.load())
            LOGI("report: the graphics chip's busy time leaves out %llu submissions whose times never came or"
                 " were not times, and %llu made while every timer was taken; its clock stepped back %llu times",
                 (unsigned long long)g.dropped, (unsigned long long)g.untimed.load(),
                 (unsigned long long)g.steppedBack);
    }
    g.on.store(false, std::memory_order_release);
    if (g.commands) vkDestroyCommandPool(g.device, g.commands, nullptr);
    if (g.pool) vkDestroyQueryPool(g.device, g.pool, nullptr);
    g.commands = VK_NULL_HANDLE;
    g.pool = VK_NULL_HANDLE;
}

VkResult vk::gpu_time::Submit(VkQueue queue, const VkSubmitInfo& submit, VkFence fence, Source source)
{
    if (!g.on.load(std::memory_order_acquire)) return vkQueueSubmit(queue, 1, &submit, fence);
    uint32_t pair;
    {
        std::lock_guard lock(g.lock);
        if (g.taken - g.collected.load(std::memory_order_acquire) >= kPairs)
        {
            g.untimed.fetch_add(1, std::memory_order_relaxed);
            return vkQueueSubmit(queue, 1, &submit, fence);
        }
        pair = uint32_t(g.taken % kPairs);
        g.live[pair].store(true, std::memory_order_relaxed);
        g.source[pair] = uint8_t(source);
        g.taken++;
    }
    g.batch.clear();
    g.batch.push_back(g.begins[pair]);
    g.batch.insert(g.batch.end(), submit.pCommandBuffers, submit.pCommandBuffers + submit.commandBufferCount);
    g.batch.push_back(g.ends[pair]);
    VkSubmitInfo timed = submit;
    timed.commandBufferCount = uint32_t(g.batch.size());
    timed.pCommandBuffers = g.batch.data();
    g.submitNs[pair] = CpuNs();
    const VkResult result = vkQueueSubmit(queue, 1, &timed, fence);
    g.submittedNs[pair] = CpuNs();
    if (result != VK_SUCCESS) g.live[pair].store(false, std::memory_order_release);
    return result;
}

void vk::gpu_time::Collect()
{
    if (!g.on.load(std::memory_order_acquire)) return;
    uint64_t taken;
    {
        std::lock_guard lock(g.lock);
        taken = g.taken;
    }
    uint64_t collected = g.collected.load(std::memory_order_relaxed), busy = 0;
    for (; collected < taken; collected++)
    {
        const uint32_t pair = uint32_t(collected % kPairs);
        if (!g.live[pair].load(std::memory_order_acquire)) continue;
        // Each query's value and then whether it is there yet.
        uint64_t results[2][2]{};
        const VkResult read = vkGetQueryPoolResults(g.device, g.pool, 2 * pair, 2, sizeof results, results,
                                                    sizeof results[0],
                                                    VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
        const uint64_t start = results[0][0] & g.mask, end = results[1][0] & g.mask;
        if ((read != VK_SUCCESS && read != VK_NOT_READY) || !results[0][1] || !results[1][1] ||
            (start == g.seen[pair][0] && end == g.seen[pair][1]))
        {
            // Not written yet. With every other pair taken behind it the
            // GPU would be half a second of submissions late with this one:
            // it is never coming, and waiting for it would leave every
            // submission from here on untimed.
            if (taken - collected < kPairs) break;
            g.dropped++;
            continue;
        }
        g.seen[pair][0] = start;
        g.seen[pair][1] = end;
        if (!Before(start, end))
        {
            g.dropped++;
            continue;
        }
        Timeline(pair, start, end);
        // The queue runs submissions in the order their pairs were taken, so
        // an end before the last one's is the chip's clock put back, and
        // counting on from the old end would count nothing until the clock
        // had caught up with it.
        if (g.anyEnd && Before(end, g.lastEnd))
        {
            g.anyEnd = false;
            g.steppedBack++;
        }
        // Submissions overlap -- the start is stamped as the command processor
        // reaches it, which can be while the last one's draws are still on --
        // so only the part past the last end is new.
        const uint64_t from = g.anyEnd && Before(start, g.lastEnd) ? g.lastEnd : start;
        if (Before(from, end))
        {
            busy += (end - from) & g.mask;
            g.bySource[g.source[pair]] += (end - from) & g.mask;
        }
        if (!g.anyEnd || Before(g.lastEnd, end)) g.lastEnd = end;
        g.anyEnd = true;
    }
    g.collected.store(collected, std::memory_order_release);
    if (!busy) return;
    const uint64_t nanoseconds = uint64_t(double(busy) * g.nanosecondsPerTick);
    g.busyNanoseconds.fetch_add(nanoseconds, std::memory_order_relaxed);
    report::Spent(report::kGpuBusy, nanoseconds);
}

uint64_t vk::gpu_time::Busy() { return g.busyNanoseconds.load(std::memory_order_relaxed); }

// Horizon's GPU timer ticks at 19.2 MHz scaled by 384/625 -- a "nanosecond"
// is 625/384 real ones, as NVN converts them -- and NVK reports 1. Left alone,
// every GPU time read 1.63 times short: a level's frames 53 ms on the chip
// when submissions came every 87 and the chip was never idle (MW2_GPU_TIMELINE).
double vk::gpu_time::NanosecondsPerTick(const VkPhysicalDeviceLimits& limits)
{
#ifdef MW2_SWITCH
    if (limits.timestampPeriod == 1.0f) return 625.0 / 384.0;
#endif
    return limits.timestampPeriod;
}

#endif

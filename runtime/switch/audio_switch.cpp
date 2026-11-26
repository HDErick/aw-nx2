// horizon::audio: audout, the system's plain PCM output -- 48 kHz, stereo,
// 16-bit. The title mixes 5.1 float; it is folded here with the weights the
// Android sink uses, so the two sound alike.
#include "horizon.h"
#include "../log.h"

#include <switch.h>
#include <malloc.h>

#include <algorithm>
#include <cstring>
#include <mutex>

namespace
{
    constexpr uint32_t kGuestChannels = 6;
    constexpr uint32_t kFrameSamples = 256;            // one title frame, 5.333 ms
    constexpr uint32_t kFramesPerBuffer = 4;           // 21.3 ms a buffer
    constexpr uint32_t kBufferSamples = kFrameSamples * kFramesPerBuffer;
    constexpr uint32_t kBufferBytes = kBufferSamples * 2 * sizeof(int16_t);   // 0x1000, as audout wants
    constexpr uint32_t kBuffers = 10;

    std::mutex g_lock;
    bool g_open = false;
    AudioOutBuffer g_buffers[kBuffers];
    int16_t* g_memory = nullptr;
    // The buffers audout does not have, and the one being filled.
    AudioOutBuffer* g_free[kBuffers];
    uint32_t g_freeCount = 0;
    AudioOutBuffer* g_filling = nullptr;
    uint32_t g_filled = 0;   // samples per channel in g_filling
    uint32_t g_queued = 0;   // buffers appended and not yet released

    void Reclaim()
    {
        for (;;)
        {
            AudioOutBuffer* released = nullptr;
            u32 count = 0;
            if (R_FAILED(audoutGetReleasedAudioOutBuffer(&released, &count)) || !count || !released) return;
            g_free[g_freeCount++] = released;
            if (g_queued) g_queued--;
        }
    }
}

bool horizon::audio::Open()
{
    std::lock_guard g(g_lock);
    if (g_open) return true;
    Result rc = audoutInitialize();
    if (R_FAILED(rc)) { LOGW("audout: initialise failed (%08X)", rc); return false; }
    rc = audoutStartAudioOut();
    if (R_FAILED(rc)) { LOGW("audout: start failed (%08X)", rc); audoutExit(); return false; }
    LOGI("audout: %u Hz, %u channels, format %d", audoutGetSampleRate(), audoutGetChannelCount(),
         int(audoutGetPcmFormat()));

    g_memory = static_cast<int16_t*>(memalign(0x1000, size_t(kBufferBytes) * kBuffers));
    if (!g_memory) { audoutStopAudioOut(); audoutExit(); return false; }
    std::memset(g_memory, 0, size_t(kBufferBytes) * kBuffers);
    for (uint32_t i = 0; i < kBuffers; i++)
    {
        AudioOutBuffer& b = g_buffers[i];
        b = {};
        b.buffer = reinterpret_cast<uint8_t*>(g_memory) + size_t(i) * kBufferBytes;
        b.buffer_size = kBufferBytes;
        b.data_size = kBufferBytes;
        b.data_offset = 0;
        g_free[i] = &b;
    }
    g_freeCount = kBuffers;
    g_open = true;
    return true;
}

void horizon::audio::Write(const float* samples, uint32_t frames)
{
    std::lock_guard g(g_lock);
    if (!g_open) return;
    Reclaim();
    constexpr float kCentre = 0.7071f, kSurround = 0.7071f, kLfe = 0.5f;
    for (uint32_t i = 0; i < frames; i++)
    {
        if (!g_filling)
        {
            // Every buffer is with audout: the output has stalled; this is dropped.
            if (!g_freeCount) return;
            g_filling = g_free[--g_freeCount];
            g_filled = 0;
        }
        const float* in = samples + size_t(i) * kGuestChannels;
        const float left = in[0] + kCentre * in[2] + kLfe * in[3] + kSurround * in[4];
        const float right = in[1] + kCentre * in[2] + kLfe * in[3] + kSurround * in[5];
        auto* out = static_cast<int16_t*>(g_filling->buffer) + size_t(g_filled) * 2;
        out[0] = int16_t(std::clamp(left, -1.0f, 1.0f) * 32767.0f);
        out[1] = int16_t(std::clamp(right, -1.0f, 1.0f) * 32767.0f);
        if (++g_filled == kBufferSamples)
        {
            armDCacheFlush(g_filling->buffer, kBufferBytes);
            if (R_SUCCEEDED(audoutAppendAudioOutBuffer(g_filling))) g_queued++;
            else g_free[g_freeCount++] = g_filling;
            g_filling = nullptr;
        }
    }
}

uint32_t horizon::audio::QueuedFrames()
{
    std::lock_guard g(g_lock);
    if (!g_open) return 0;
    Reclaim();
    return g_queued * kFramesPerBuffer + (g_filling ? g_filled / kFrameSamples : 0);
}

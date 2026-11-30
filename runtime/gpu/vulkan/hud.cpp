// See hud.h.
#ifdef MW2_HAVE_VULKAN
#include "hud.h"
#include "renderer.h"
#include "util.h"
#include "../../env.h"
#include "../../loading_progress.h"
#include "../../log.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <mutex>

namespace
{
    using Clock = std::chrono::steady_clock;

    // Five by seven dots a character, a row a byte, the leftmost dot 0x10.
    struct Glyph { char c; uint8_t rows[7]; };
    constexpr Glyph kGlyphs[] = {
        { '0', { 0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E } },
        { '1', { 0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E } },
        { '2', { 0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F } },
        { '3', { 0x1E, 0x01, 0x01, 0x0E, 0x01, 0x01, 0x1E } },
        { '4', { 0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02 } },
        { '5', { 0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E } },
        { '6', { 0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E } },
        { '7', { 0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08 } },
        { '8', { 0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E } },
        { '9', { 0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C } },
        { 'F', { 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10 } },
        { 'P', { 0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10 } },
        { 'S', { 0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E } },
        { 'M', { 0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11 } },
        { 'A', { 0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11 } },
        { 'X', { 0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11 } },
        { '.', { 0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C } },
        // The loading bar's (RecordLoading).
        { 'L', { 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F } },
        { 'O', { 0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E } },
        { 'D', { 0x1E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1E } },
        { 'I', { 0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E } },
        { 'N', { 0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11 } },
        { 'G', { 0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F } },
        { 'H', { 0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11 } },
        { 'E', { 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F } },
        { 'R', { 0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11 } },
        { '/', { 0x01, 0x01, 0x02, 0x04, 0x08, 0x10, 0x10 } },
        { '%', { 0x18, 0x19, 0x02, 0x04, 0x08, 0x13, 0x03 } },
    };

    constexpr uint32_t kSlots = 4;      // at least the presenter's frames in flight
    constexpr uint32_t kBars = 100;     // the frames the graph shows
    constexpr uint32_t kTimes = 256;    // the frames' times kept

    struct Slot
    {
        VkBuffer buffer = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        uint8_t* mapped = nullptr;
        uint32_t width = 0, height = 0;
    };

    struct State
    {
        std::mutex lock;
        uint64_t lastSerial = 0;
        bool any = false;
        Clock::time_point lastShown{};
        float intervalMs[kTimes]{};
        Clock::time_point at[kTimes]{};
        uint32_t count = 0;               // the times recorded, ever
        // What the text says, worked out four times a second.
        uint32_t fps = 0;
        float longestMs = 0;
        Clock::time_point textAt{};
        Slot slots[kSlots];
        bool warned = false;
        // The loading bar's (RecordLoading): its own buffers, the fraction it
        // last showed, and whether the log has said it is up.
        Slot loadSlots[kSlots];
        float loadShown = 0;
        bool loadSaid = false;
        bool loadDone = false;
    } g;

    struct Pixels
    {
        uint8_t* base;
        uint32_t width, height;
        bool bgra;

        void Fill(int x, int y, int w, int h, uint8_t r, uint8_t gr, uint8_t b)
        {
            const int x0 = std::max(x, 0), y0 = std::max(y, 0);
            const int x1 = std::min(x + w, int(width)), y1 = std::min(y + h, int(height));
            const uint8_t pixel[4] = { bgra ? b : r, gr, bgra ? r : b, 255 };
            for (int yy = y0; yy < y1; yy++)
            {
                uint8_t* at = base + (size_t(yy) * width + size_t(x0)) * 4;
                for (int xx = x0; xx < x1; xx++, at += 4) std::memcpy(at, pixel, 4);
            }
        }

        // `dot` pixels a dot.
        void Text(int x, int y, int dot, const char* text, uint8_t r, uint8_t gr, uint8_t b)
        {
            for (; *text; text++, x += 6 * dot)
                for (const Glyph& glyph : kGlyphs)
                {
                    if (glyph.c != *text) continue;
                    for (int row = 0; row < 7; row++)
                        for (int column = 0; column < 5; column++)
                            if (glyph.rows[row] & (0x10 >> column))
                                Fill(x + column * dot, y + row * dot, dot, dot, r, gr, b);
                    break;
                }
        }
    };

    bool ByteOrder(VkFormat format, bool& bgra)
    {
        switch (format)
        {
        case VK_FORMAT_B8G8R8A8_UNORM:
        case VK_FORMAT_B8G8R8A8_SRGB:
            bgra = true;
            return true;
        case VK_FORMAT_R8G8B8A8_UNORM:
        case VK_FORMAT_R8G8B8A8_SRGB:
        case VK_FORMAT_A8B8G8R8_UNORM_PACK32:
        case VK_FORMAT_A8B8G8R8_SRGB_PACK32:
            bgra = false;
            return true;
        default:
            return false;
        }
    }

    void Free(VkDevice device, Slot& s)
    {
        if (s.buffer) vkDestroyBuffer(device, s.buffer, nullptr);
        if (s.memory) vkFreeMemory(device, s.memory, nullptr);
        s = Slot{};
    }

    bool Make(VkDevice device, VkPhysicalDevice physical, Slot& s, uint32_t width, uint32_t height)
    {
        VkBufferCreateInfo info{ VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
        info.size = VkDeviceSize(width) * height * 4;
        info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        if (vkCreateBuffer(device, &info, nullptr, &s.buffer) != VK_SUCCESS) return false;
        VkMemoryRequirements needs{};
        vkGetBufferMemoryRequirements(device, s.buffer, &needs);
        VkPhysicalDeviceMemoryProperties memory{};
        vkGetPhysicalDeviceMemoryProperties(physical, &memory);
        const uint32_t type = vk::util::FindMemory(memory, needs.memoryTypeBits,
                                                   VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                                       VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        if (type == UINT32_MAX) return false;
        VkMemoryAllocateInfo allocate{ VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
        allocate.allocationSize = needs.size;
        allocate.memoryTypeIndex = type;
        if (vkAllocateMemory(device, &allocate, nullptr, &s.memory) != VK_SUCCESS) return false;
        if (vkBindBufferMemory(device, s.buffer, s.memory, 0) != VK_SUCCESS) return false;
        void* mapped = nullptr;
        if (vkMapMemory(device, s.memory, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS) return false;
        s.mapped = static_cast<uint8_t*>(mapped);
        s.width = width;
        s.height = height;
        return true;
    }
}

bool vk::hud::On()
{
    static const bool on = env::Flag("MW2_SHOW_FPS");
    return on;
}

void vk::hud::Shown(uint64_t serial)
{
    if (!On() || !serial) return;
    std::lock_guard guard(g.lock);
    if (serial == g.lastSerial) return;
    g.lastSerial = serial;
    const auto now = Clock::now();
    if (g.any)
    {
        const uint32_t i = g.count++ % kTimes;
        g.intervalMs[i] = std::chrono::duration<float, std::milli>(now - g.lastShown).count();
        g.at[i] = now;
    }
    g.any = true;
    g.lastShown = now;
}

void vk::hud::Record(const Draw& draw)
{
    if (!On() || !draw.commands || !draw.target) return;
    bool bgra = false;
    if (!ByteOrder(draw.format, bgra))
    {
        if (!g.warned)
        {
            g.warned = true;
            LOGW("hud: the window's format (%d) is not one the frame rate counter draws in", int(draw.format));
        }
        return;
    }
    // In a 720-line window's pixels, and that many times over in a larger one.
    const int k = int(std::max(1u, draw.extent.height / 720u));
    const int pad = 6 * k, big = 3 * k, small = 2 * k, bar = 2 * k, graph = 30 * k, gap = 4 * k;
    const uint32_t width = uint32_t(2 * pad + int(kBars) * bar);
    const uint32_t height = uint32_t(pad + 7 * big + gap + 7 * small + gap + graph + pad);
    const int left = 8 * k, top = 8 * k;
    if (width + uint32_t(left) > draw.extent.width || height + uint32_t(top) > draw.extent.height) return;

    std::lock_guard guard(g.lock);
    Slot& s = g.slots[draw.slot % kSlots];
    if (s.width != width || s.height != height)
    {
        // The presenter waited for this slot's last frame: its copy is done.
        Free(draw.device, s);
        if (!Make(draw.device, draw.physical, s, width, height))
        {
            Free(draw.device, s);
            return;
        }
    }

    const auto now = Clock::now();
    if (now - g.textAt >= std::chrono::milliseconds(250))
    {
        g.textAt = now;
        uint32_t frames = 0;
        float longest = 0;
        for (uint32_t n = 0; n < std::min(g.count, kTimes); n++)
        {
            const uint32_t i = (g.count - 1 - n) % kTimes;
            if (now - g.at[i] > std::chrono::seconds(1)) break;
            frames++;
            longest = std::max(longest, g.intervalMs[i]);
        }
        g.fps = frames;
        g.longestMs = longest;
    }

    Pixels p{ s.mapped, width, height, bgra };
    p.Fill(0, 0, int(width), int(height), 16, 16, 20);
    char text[32];
    std::snprintf(text, sizeof text, "%u FPS", g.fps);
    p.Text(pad, pad, big, text, 255, 255, 255);
    std::snprintf(text, sizeof text, "MAX %.1fMS", double(g.longestMs));
    const int textY = pad + 7 * big + gap;
    p.Text(pad, textY, small, text, 200, 200, 200);
    // A bar a frame, the newest at the right: 0 to 50 ms over the graph's
    // height, and a line where 60 frames a second's 16.7 ms is.
    const int graphY = textY + 7 * small + gap;
    p.Fill(pad, graphY, int(kBars) * bar, graph, 40, 40, 48);
    for (uint32_t n = 0; n < std::min(g.count, kBars); n++)
    {
        const float ms = g.intervalMs[(g.count - 1 - n) % kTimes];
        const int h = std::clamp(int(ms / 50.0f * float(graph) + 0.5f), 1, graph);
        const int x = pad + int(kBars - 1 - n) * bar;
        if (ms <= 17.5f) p.Fill(x, graphY + graph - h, bar, h, 60, 200, 80);
        else if (ms <= 34.0f) p.Fill(x, graphY + graph - h, bar, h, 230, 200, 40);
        else p.Fill(x, graphY + graph - h, bar, h, 230, 60, 50);
    }
    p.Fill(pad, graphY + graph - int(16.7f / 50.0f * float(graph) + 0.5f), int(kBars) * bar, k, 150, 150, 160);

    // Over what the frame's copy, the sharpening or a screen wrote there.
    vk::util::Barrier(draw.commands, draw.target, VK_IMAGE_ASPECT_COLOR_BIT,
                      VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                      VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                      VK_ACCESS_TRANSFER_WRITE_BIT,
                      VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                      VK_PIPELINE_STAGE_TRANSFER_BIT);
    VkBufferImageCopy copy{};
    copy.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
    copy.imageOffset = { left, top, 0 };
    copy.imageExtent = { width, height, 1 };
    vkCmdCopyBufferToImage(draw.commands, s.buffer, draw.target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
}

bool vk::hud::LoadingOn()
{
#if defined(MW2_SWITCH)
    static const bool on = !env::Text("MW2_LOADING_BAR") || env::Flag("MW2_LOADING_BAR");
#else
    static const bool on = env::Flag("MW2_LOADING_BAR");
#endif
    return on;
}

void vk::hud::RecordLoading(const Draw& draw)
{
    // The start-up's splash screens only, until the first menu is up: the
    // first lull of four seconds with nothing read and nothing compiling (the
    // menu waiting for the player), or play begun, ends it for good.
    if (g.loadDone) return;
    const loading::Progress zones = loading::Now();
    uint32_t asked = 0, built = 0;
    uint64_t longest = 0;
    vk::renderer::PipelineWork(asked, built, longest);
    // With a build under way: a pipeline the driver never finished would keep
    // the count short for good.
    const bool compiling = asked > built && longest > 0;
    if (vk::renderer::InPlay() || (zones.started && zones.idleSeconds >= 4.0 && !compiling))
    {
        g.loadDone = true;
        loading::End();
        LOGI("loading: the start-up is over (%s); the loading bar is not drawn again",
             vk::renderer::InPlay() ? "play has begun" : "nothing read for four seconds");
        return;
    }
    // Ended as above with the bar left out too, so the reads stop being counted.
    if (!zones.started || !LoadingOn() || !draw.commands || !draw.target) return;
    bool bgra = false;
    if (!ByteOrder(draw.format, bgra)) return;

    // In a 720-line window's pixels, and that many times over in a larger one.
    const int k = int(std::max(1u, draw.extent.height / 720u));
    const int pad = 4 * k, dot = 2 * k, gap = 4 * k, barH = 8 * k, thinH = 3 * k;
    const uint32_t width = std::min<uint32_t>(draw.extent.width - 16 * uint32_t(k), uint32_t(420 * k));
    const uint32_t height = uint32_t(pad + 7 * dot + gap + barH + gap + 7 * dot + gap + thinH + pad);
    if (height + uint32_t(40 * k) > draw.extent.height) return;
    const int left = int(draw.extent.width - width) / 2;
    const int top = int(draw.extent.height - height) - 40 * k;

    std::lock_guard guard(g.lock);
    if (!g.loadSaid)
    {
        g.loadSaid = true;
        LOGI("loading: the bar is drawn over the start-up (MW2_LOADING_BAR=0 leaves it out)");
    }
    Slot& s = g.loadSlots[draw.slot % kSlots];
    if (s.width != width || s.height != height)
    {
        Free(draw.device, s);
        if (!Make(draw.device, draw.physical, s, width, height))
        {
            Free(draw.device, s);
            return;
        }
    }

    // Never back down.
    g.loadShown = std::max(g.loadShown, std::clamp(zones.fraction, 0.0f, 1.0f));

    Pixels p{ s.mapped, width, height, bgra };
    p.Fill(0, 0, int(width), int(height), 12, 12, 16);
    char text[48];
    std::snprintf(text, sizeof text, "LOADING %u%%", unsigned(g.loadShown * 100.0f + 0.5f));
    p.Text(pad, pad, dot, text, 235, 235, 235);
    const int barY = pad + 7 * dot + gap;
    const int barW = int(width) - 2 * pad;
    p.Fill(pad, barY, barW, barH, 40, 40, 48);
    p.Fill(pad, barY, int(float(barW) * g.loadShown + 0.5f), barH, 235, 235, 235);
    // The driver's pipelines still to build: what the logo waits on the
    // first time a title starts.
    const int shaderY = barY + barH + gap;
    if (compiling)
    {
        std::snprintf(text, sizeof text, "SHADERS %u/%u", built, asked);
        p.Text(pad, shaderY, dot, text, 170, 170, 180);
        const int thinY = shaderY + 7 * dot + gap;
        p.Fill(pad, thinY, barW, thinH, 40, 40, 48);
        p.Fill(pad, thinY, int(float(barW) * float(built) / float(asked) + 0.5f), thinH, 120, 170, 255);
    }

    vk::util::Barrier(draw.commands, draw.target, VK_IMAGE_ASPECT_COLOR_BIT,
                      VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                      VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                      VK_ACCESS_TRANSFER_WRITE_BIT,
                      VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                      VK_PIPELINE_STAGE_TRANSFER_BIT);
    VkBufferImageCopy copy{};
    copy.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
    copy.imageOffset = { left, top, 0 };
    copy.imageExtent = { width, height, 1 };
    vkCmdCopyBufferToImage(draw.commands, s.buffer, draw.target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
}

void vk::hud::Destroy(VkDevice device)
{
    std::lock_guard guard(g.lock);
    for (Slot& s : g.slots) Free(device, s);
    for (Slot& s : g.loadSlots) Free(device, s);
}
#endif

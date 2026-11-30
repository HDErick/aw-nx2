// See splash.h.
#include "splash.h"
#include "screen.h"
#include "png.h"
#include "env.h"
#include "log.h"

#include <algorithm>
#include <atomic>
#include <fstream>
#include <iterator>
#include <vector>

namespace
{
    std::atomic<bool> g_drawn{ false };

    // The picture, read once on the presenter's thread: the middle square of
    // it, as screen::Sheet::Picture takes a square.
    struct Art
    {
        bool read = false;
        std::vector<uint8_t> rgba;
        uint32_t side = 0;
    } g_art;

    bool On()
    {
#if defined(MW2_SWITCH)
        static const bool on = !env::Text("MW2_SPLASH") || env::Flag("MW2_SPLASH");
#else
        static const bool on = env::Flag("MW2_SPLASH");
#endif
        return on;
    }

    void ReadArt()
    {
        if (g_art.read) return;
        g_art.read = true;
        const char* path = env::Text("MW2_SPLASH_IMAGE");
        if (!path) return;
        std::ifstream in(path, std::ios::binary);
        if (!in) return;
        const std::vector<uint8_t> file((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        std::vector<uint8_t> rgba;
        uint32_t width = 0, height = 0;
        const char* error = "";
        if (!png::Read(file, rgba, width, height, error))
        {
            LOGW("splash: %s cannot be read: %s", path, error);
            return;
        }
        const uint32_t side = std::min(width, height);
        if (!side) return;
        const uint32_t x0 = (width - side) / 2, y0 = (height - side) / 2;
        g_art.rgba.resize(size_t(side) * side * 4);
        for (uint32_t y = 0; y < side; y++)
            std::copy_n(&rgba[(size_t(y0 + y) * width + x0) * 4], size_t(side) * 4, &g_art.rgba[size_t(y) * side * 4]);
        g_art.side = side;
        LOGI("splash: %s (%ux%u) over the start-up", path, width, height);
    }
}

void splash::Drawn()
{
    if (g_drawn.load(std::memory_order_relaxed)) return;
    if (!g_drawn.exchange(true) && g_art.side) LOGI("splash: the title's first picture; the splash fades out");
}

bool splash::Picture(uint32_t windowWidth, uint32_t windowHeight, screen::Image& image)
{
    if (!On() || g_drawn.load(std::memory_order_relaxed) || !windowWidth || !windowHeight) return false;
    ReadArt();
    if (!g_art.side) return false;
    constexpr uint64_t kVersion = 1;
    if (image.version == kVersion && image.height == windowHeight && image.width == (windowWidth & ~1u)) return true;
    // A sheet the window's shape, 360 units tall: black, and the picture in
    // the middle, half the window's height.
    const float sheetHeight = 360, sheetWidth = 360.0f * float(windowWidth) / float(windowHeight);
    screen::Sheet sheet(image, windowHeight, sheetWidth, sheetHeight, kVersion);
    sheet.Fill(0, 0, sheetWidth, sheetHeight, screen::kBar);
    image.outline = 0;
    const float size = 180;
    sheet.Picture((sheetWidth - size) / 2, (sheetHeight - size) / 2, size, g_art.rgba, g_art.side);
    return true;
}

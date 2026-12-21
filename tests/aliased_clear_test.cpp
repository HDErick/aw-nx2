// How much of a colour image D3D's Clear of its surface clears
// (runtime/gpu/vulkan/aliased_clear.h), checked on a PC.
//
//   * A rectangle over the whole of the image clears it whole, at 1x, 2x and
//     4x, and one that reaches past it clears no more than the image.
//   * A rectangle that stops short of the image's last pixel, across or down,
//     clears the pixels it covers and no others: before, such a clear was not
//     made at all, and the image kept what the frames before left in it.
//   * A surface of another width in tiles is not this image's, and a rectangle
//     with no samples clears nothing.
#include "gpu/vulkan/aliased_clear.h"

#include <cstdint>
#include <cstdio>
#include <string>

namespace
{
    int g_failures = 0;
    int g_checks = 0;

    void Check(bool ok, const std::string& what)
    {
        g_checks++;
        if (ok) return;
        g_failures++;
        std::fprintf(stderr, "FAIL: %s\n", what.c_str());
    }

    bool Is(const vk::aliased::Extent& extent, uint32_t width, uint32_t height)
    {
        return extent.width == width && extent.height == height;
    }
}

int main()
{
    using namespace vk::aliased;

    // 1280 by 720 at 1x: 16 tiles a row.
    Check(TilesPerRow(1280, 0) == 16, "1280 samples a row are 16 tiles");
    Check(TilesPerRow(1281, 0) == 17, "a sample more is a tile more");
    {
        const Extent whole = Cleared(1280, 0, 1280, 720, 16, 1280, 720);
        Check(Is(whole, 1280, 720) && Whole(whole, 1280, 720), "a rectangle over the image clears it whole");
        const Extent past = Cleared(1280, 0, 1280, 720, 16, 1280, 736);
        Check(Is(past, 1280, 720) && Whole(past, 1280, 720), "one that reaches past its rows clears no more than it");
        const Extent part = Cleared(1280, 0, 1280, 720, 16, 1278, 718);
        Check(Is(part, 1278, 718) && !Whole(part, 1280, 720), "one that stops two short clears what it covers");
        const Extent rows = Cleared(1280, 0, 1280, 720, 16, 1280, 360);
        Check(Is(rows, 1280, 360) && !Whole(rows, 1280, 720), "the upper half only is a part");
        const Extent columns = Cleared(1280, 0, 1280, 720, 16, 640, 720);
        Check(Is(columns, 640, 720) && !Whole(columns, 1280, 720), "the left half only is a part");
    }
    // A tall surface, 1040 by 4096 at 13 tiles a row, and a rectangle over a
    // strip at its top: what the last campaign mission clears once a frame.
    Check(TilesPerRow(1040, 0) == 13, "1040 samples a row are 13 tiles");
    {
        const Extent strip = Cleared(1040, 0, 1040, 4096, 13, 960, 256);
        Check(Is(strip, 960, 256) && !Whole(strip, 1040, 4096), "a strip of a tall image is a part");
        const Extent other = Cleared(1040, 0, 1040, 4096, 16, 960, 256);
        Check(!other.width && !other.height, "over a surface of another width it clears none of it");
    }
    // An image narrower than its surface's pitch: 1264 of 1280.
    {
        const Extent whole = Cleared(1280, 0, 1264, 720, 16, 1280, 720);
        Check(Whole(whole, 1264, 720), "a rectangle over the pitch clears an image narrower than it whole");
    }
    // 2x: twice the rows of samples. 640 by 360 pixels are 640 by 720 samples.
    {
        Check(TilesPerRow(640, 1) == 8, "2x does not widen a row");
        const Extent whole = Cleared(640, 1, 640, 360, 8, 640, 720);
        Check(Whole(whole, 640, 360), "2x: all the samples are the whole image");
        const Extent part = Cleared(640, 1, 640, 360, 8, 640, 360);
        Check(Is(part, 640, 180), "2x: half the rows of samples are half the rows of pixels");
    }
    // 4x: twice the columns too. 640 by 360 pixels are 1280 by 720 samples.
    {
        Check(TilesPerRow(640, 2) == 16, "4x widens a row to twice the tiles");
        const Extent whole = Cleared(640, 2, 640, 360, 16, 1280, 720);
        Check(Whole(whole, 640, 360), "4x: all the samples are the whole image");
        const Extent part = Cleared(640, 2, 640, 360, 16, 1276, 716);
        Check(Is(part, 638, 358) && !Whole(part, 640, 360), "4x: four samples short are two pixels short");
    }
    // Not this image's surface, and nothing to clear.
    {
        Check(Is(Cleared(1280, 0, 1280, 720, 8, 640, 720), 0, 0), "a surface of other tiles a row is not the image's");
        Check(Is(Cleared(1280, 0, 1280, 720, 16, 1280, 0), 0, 0), "no rows clear nothing");
        Check(Is(Cleared(1280, 0, 1280, 720, 16, 0, 720), 0, 0), "no columns clear nothing");
        Check(Is(Cleared(640, 2, 640, 360, 16, 1, 720), 0, 0), "4x: one sample across is no pixel");
    }
    std::printf("aliased clear: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}

// D3D's Clear of a colour surface, as the depth-only rectangle the title's
// library draws over the surface's tiles (ClearAliasedColour,
// renderer_targets.cpp), with no device: how much of a colour image that
// lives in those tiles the rectangle clears.
//
// The rectangle is from the surface's first sample, so many samples across
// and down. A colour image is the surface's when it has as many tiles a row;
// it is cleared whole where the rectangle reaches its last pixel, and
// otherwise over the pixels the rectangle's samples are. A surface that is not
// a whole number of tiles is cleared so.
#pragma once

#include <algorithm>
#include <cstdint>

namespace vk::aliased
{
    // A surface's samples, as its register says them: 0 is 1x, 1 is 2x, which
    // doubles the rows, and 2 is 4x, which doubles the columns too.
    constexpr uint32_t Wide(uint32_t samples) { return samples == 2 ? 1 : 0; }
    constexpr uint32_t Tall(uint32_t samples) { return samples ? 1 : 0; }

    // A tile is 80 samples by 16.
    constexpr uint32_t TilesPerRow(uint32_t pitch, uint32_t samples)
    {
        return ((pitch << Wide(samples)) + 79) / 80;
    }

    struct Extent
    {
        uint32_t width = 0, height = 0;  // in the image's pixels; none when either is 0
    };

    // What a rectangle `across` samples by `down`, over a surface of
    // `tilesPerRow` tiles a row, clears of an image `width` by `height` pixels
    // whose surface has `pitch` pixels a row at `samples`.
    constexpr Extent Cleared(uint32_t pitch, uint32_t samples, uint32_t width, uint32_t height,
                             uint32_t tilesPerRow, uint32_t across, uint32_t down)
    {
        if (TilesPerRow(pitch, samples) != tilesPerRow) return {};
        const Extent extent{ std::min(width, across >> Wide(samples)), std::min(height, down >> Tall(samples)) };
        return extent.width && extent.height ? extent : Extent{};
    }

    constexpr bool Whole(const Extent& extent, uint32_t width, uint32_t height)
    {
        return extent.width == width && extent.height == height;
    }
}

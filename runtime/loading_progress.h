#pragma once
// How far the title has got through loading its zones (the .ff files), for
// the bar the presenter draws over the start-up's logo (gpu/vulkan/hud.h):
// the bytes it has read of each zone it opened, of their sizes. A load is
// the zones read with less than three seconds between them; the next one
// counts from nothing again.
#include <cstdint>

namespace loading
{
    // A read of a file the title asked for: its name, its size, and where the
    // read ended in it. Anything but a zone is not counted.
    void Read(const char* name, uint64_t size, uint64_t end);

    struct Progress
    {
        bool active = false;   // a zone read in the last second and a half
        float fraction = 0;    // of the current load's bytes, 0 to 1
        uint32_t zones = 0;    // the current load's zones
    };
    Progress Now();
}

#pragma once
// How far the title's start-up has got loading what its first menu needs,
// for the bar the presenter draws over the start-up's splash screens
// (gpu/vulkan/hud.h). Every file the title reads counts until the start-up
// ends: the bytes read, of what the last start-up read in all
// (MW2_LOADING_FILE remembers it, a file a title), or on a first start of
// the files opened. Once it has ended a read costs one atomic load.
#include <cstdint>

namespace loading
{
    // A read of a file the title asked for: its name, its size, where the
    // read ended in it, and the bytes it read.
    void Read(const char* name, uint64_t size, uint64_t end, uint64_t bytes);

    struct Progress
    {
        bool started = false;    // the title has read something
        bool ended = false;      // End has been called
        float fraction = 0;      // 0 to 1
        double idleSeconds = 0;  // since the last read
        uint64_t bytes = 0;      // read so far
    };
    Progress Now();

    // The start-up is over (its first menu is up): what it read is
    // remembered for the next, and reads are no longer counted.
    void End();
    bool Ended();   // one atomic load, for the reads' path
}

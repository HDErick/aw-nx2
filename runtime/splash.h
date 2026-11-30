#pragma once
// A splash over the start-up's black screen: from the renderer's start until
// the title's first frame with something drawn in it (its first logo), a
// picture in the middle of a black window, laid over as the system's screens
// are (screen.h, the presenter's overlay) and faded out as the title's own
// pictures come. The picture is MW2_SPLASH_IMAGE, a PNG (the Switch's
// sdmc:/aw-nx2/splash.png, which switch/windows/build.ps1 makes from the
// launcher's icon); with none there is no splash. On by default on the Switch,
// MW2_SPLASH=1 elsewhere and MW2_SPLASH=0 for none.
#include <cstdint>

namespace screen { struct Image; }

namespace splash
{
    // The renderer's frame had draws: the splash is over. Any thread.
    void Drawn();
    // The splash for a window that size, while it is up: false once the
    // title has drawn, or with no picture.
    bool Picture(uint32_t windowWidth, uint32_t windowHeight, screen::Image& image);
}

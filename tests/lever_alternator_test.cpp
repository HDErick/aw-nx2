// MW2_LEVER_ALTERNATE's rule (runtime/gpu/lever_alternator.h): the first look
// starts the first window, with the levers off; each window is `period`
// seconds; the arm changes once at the end of each and not before.
#include "gpu/lever_alternator.h"

#include <cstdio>

namespace
{
    int g_failures = 0;

    void Check(bool ok, const char* what)
    {
        if (!ok) { std::printf("FAIL: %s\n", what); g_failures++; }
    }
}

int main()
{
    gpu::levers::Alternator off;
    Check(!off.Step(0.0) && !off.Step(100.0), "a period of 0 never flips");

    gpu::levers::Alternator a;
    a.period = 20.0;
    Check(!a.Step(1000.0), "the first look starts a window, it does not flip");
    Check(!a.on, "the first window is the levers off");
    Check(!a.Step(1019.9), "no flip before the window is over");
    Check(a.Step(1020.0) && a.on, "the first flip, at the window's end, is to on");
    Check(!a.Step(1039.0) && a.on, "the second window runs its full length");
    Check(a.Step(1040.5) && !a.on, "the second flip is back to off");
    // A long batch overshoots the end of a window: the next window is a full
    // period from the flip, not from the schedule, so no arm gets a short one.
    Check(!a.Step(1059.0), "the window after a late flip starts at the flip");
    Check(a.Step(1060.5) && a.on, "and ends a full period on");

    int flips = 0;
    gpu::levers::Alternator b;
    b.period = 5.0;
    for (int tenths = 0; tenths <= 600; tenths++)
        if (b.Step(double(tenths) / 10.0)) flips++;
    Check(flips == 12, "60 s of 5 s windows flip twelve times");

    if (g_failures) return 1;
    std::printf("lever alternator: ok\n");
    return 0;
}

// When MW2_LEVER_ALTERNATE flips the levers (levers.h): every `period`
// seconds from the first look, to the arm that is not the current one. The
// clock is the caller's, so the rule is testable on the host.
#pragma once

namespace gpu::levers
{
    struct Alternator
    {
        double period = 0.0;
        double nextAt = -1.0;
        bool on = false;

        // True when `now` (seconds) is at or past the end of the window; `on` is then the new arm.
        bool Step(double now)
        {
            if (period <= 0.0) return false;
            if (nextAt < 0.0) { nextAt = now + period; return false; }
            if (now < nextAt) return false;
            on = !on;
            nextAt = now + period;
            return true;
        }
    };
}

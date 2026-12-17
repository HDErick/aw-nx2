#pragma once
// "Unlock campaign missions" (MW2_UNLOCK_MISSIONS=1, off unless asked for).
// It is not part of "Unlock everything" (MW2_UNLOCK_ALL, aw_unlock_all.cpp),
// which hooks the rows of mp/unlocktable.csv and reaches no mission. The
// campaign's Mission Select opens every mission's card with the title's own
// dvar mis_cheat (docs/AW-BRINGUP.md, "Mission Select"; the Android and PC
// ports checked `MW2_CONSOLE=22:set mis_cheat 1`), so this sends that line
// once, a while after the first input poll, when the menus are up. Choosing
// an earlier mission then asks, and overwrites the campaign save if confirmed.
#include "env.h"

namespace campaign_unlock
{
    inline constexpr double kAtSeconds = 22.0;   // the time AW-BRINGUP.md's check used
    inline constexpr const char* kLine = "set mis_cheat 1";

    // The player asked for it. MW2_UNLOCK_ALL has no say here.
    inline bool Enabled() { return env::Flag("MW2_UNLOCK_MISSIONS"); }

    // The line to run now, or null: once when `enabled` and kAtSeconds have
    // gone. `sent` is the caller's own memory of it.
    inline const char* Due(bool enabled, bool& sent, double seconds)
    {
        if (!enabled || sent || seconds < kAtSeconds) return nullptr;
        sent = true;
        return kLine;
    }
}

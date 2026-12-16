#pragma once
// "Unlock everything" in the campaign. The multiplayer's half of the switch
// (aw_unlock_all.cpp) hooks the rows of mp/unlocktable.csv and reaches no
// mission; the campaign's Mission Select opens every mission's card with the
// title's own dvar mis_cheat (docs/AW-BRINGUP.md, "Mission Select"; the
// Android port checked `MW2_CONSOLE=22:set mis_cheat 1`). So the switch sends
// that line once, a while after the start, when the menus are up.
namespace campaign_unlock
{
    inline constexpr double kAtSeconds = 22.0;   // the time AW-BRINGUP.md's check used
    inline constexpr const char* kLine = "set mis_cheat 1";

    // The line to run now, or null: once when `unlockAll` is on and kAtSeconds
    // have gone. `sent` is the caller's own memory of it.
    inline const char* Due(bool unlockAll, bool& sent, double seconds)
    {
        if (!unlockAll || sent || seconds < kAtSeconds) return nullptr;
        sent = true;
        return kLine;
    }
}

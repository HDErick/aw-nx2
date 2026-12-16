// MW2_BALANCE's rule (renderer_balance.cpp), with no device: which of the
// renderer's own thread and the graphics chip holds the frames back, from the
// two times a frame of each window of play.
//
// The one whose time is over the other's by a fifth holds them. Two windows
// in a row that say the other side change the side, a window that does not
// say so starts the count again, and the side starts as the chip's.
#pragma once

#include <cstdint>

namespace vk::balance
{
    // Two seconds of play at thirty frames a second.
    constexpr uint32_t kWindowFrames = 60;
    // The one time over the other that says which holds the frames back.
    constexpr double kLean = 1.2;
    constexpr uint32_t kStreak = 2;

    struct Side
    {
        bool processor = false;  // the side: the processor's time is saved
        uint32_t streak = 0;     // windows in a row that said the other side
    };

    // A window of play was measured: true when it changed the side.
    inline bool Window(Side& side, double ownMs, double chipMs)
    {
        const bool other = side.processor ? chipMs > kLean * ownMs : ownMs > kLean * chipMs;
        side.streak = other ? side.streak + 1 : 0;
        if (side.streak < kStreak) return false;
        side.streak = 0;
        side.processor = !side.processor;
        return true;
    }
}

// MW2_BALANCE's rule (runtime/gpu/vulkan/balance_side.h): the rule alone, with
// no device, on the times a frame the Switch measured.
//
//   * The side starts as the chip's.
//   * The renderer's thread a fifth over the chip in two windows of play in a
//     row changes it to the processor's; one window does not.
//   * A window that does not say the other side starts the count again.
//   * Neither a fifth over the other: the side stays, whichever it is.
//   * The count starts again after a change, so the way back takes two windows
//     as well.
#include "gpu/vulkan/balance_side.h"

#include <cstdio>
#include <string>

namespace
{
    namespace balance = vk::balance;

    int g_failures = 0;
    int g_checks = 0;

    void Check(bool ok, const std::string& what)
    {
        g_checks++;
        if (ok) return;
        g_failures++;
        std::fprintf(stderr, "FAIL: %s\n", what.c_str());
    }

    // Multiplayer on Terrace, standing, at the console's own clocks: the thread
    // holds the frames back.
    constexpr double kTerraceOwn = 33.9, kTerraceChip = 25.6;
    // Exo Zombies' first round, standing: neither is a fifth over the other.
    constexpr double kZombiesOwn = 25.1, kZombiesChip = 25.7;
    // Induction's street in the hand: the chip holds them back.
    constexpr double kStreetOwn = 33.0, kStreetChip = 40.8;
}

int main()
{
    {
        balance::Side side;
        Check(!side.processor && !side.streak, "the side starts as the chip's");
        // What docs/switches.md tells the player: 60 world frames a window.
        Check(balance::kWindowFrames == 60, "a window is 60 frames");
    }
    {
        balance::Side side;
        Check(!balance::Window(side, kTerraceOwn, kTerraceChip) && !side.processor,
              "one window of Terrace does not change the side");
        Check(balance::Window(side, kTerraceOwn, kTerraceChip) && side.processor,
              "the second in a row changes it to the processor's");
        Check(!side.streak, "the count starts again after a change");
        // What the same view measured once indices were kept.
        for (int window = 0; window < 100; window++)
            Check(!balance::Window(side, 31.5, 25.8) && side.processor, "Terrace stays on the processor's side");
        Check(!balance::Window(side, 25.0, 29.0) && !balance::Window(side, 25.0, 29.0) && side.processor,
              "the chip over the thread by less than a fifth leaves the side");
        Check(!balance::Window(side, kStreetOwn, kStreetChip) && side.processor,
              "one window of the chip a fifth over the thread does not change it back");
        Check(balance::Window(side, kStreetOwn, kStreetChip) && !side.processor,
              "the second in a row changes it back to the chip's");
    }
    {
        balance::Side side;
        bool changed = false;
        for (int window = 0; window < 100; window++) changed |= balance::Window(side, kZombiesOwn, kZombiesChip);
        Check(!changed && !side.processor, "Exo Zombies stays on the chip's side");
        for (int window = 0; window < 100; window++) changed |= balance::Window(side, kStreetOwn, kStreetChip);
        Check(!changed && !side.processor, "the chip holding the frames back stays on the chip's side");
    }
    {
        balance::Side side;
        bool changed = balance::Window(side, kTerraceOwn, kTerraceChip);
        changed |= balance::Window(side, kZombiesOwn, kZombiesChip);
        changed |= balance::Window(side, kTerraceOwn, kTerraceChip);
        Check(!changed && !side.processor && side.streak == 1,
              "a window that does not say the other side starts the count again");
        Check(balance::Window(side, kTerraceOwn, kTerraceChip) && side.processor, "and two in a row after it change it");
    }
    {
        balance::Side side;
        Check(!balance::Window(side, 29.9, 25.0) && !balance::Window(side, 29.9, 25.0) && !side.processor,
              "under a fifth over the chip is not the processor's side");
        Check(!balance::Window(side, 30.1, 25.0) && balance::Window(side, 30.1, 25.0) && side.processor,
              "over a fifth is");
    }
    std::printf("balance side: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}

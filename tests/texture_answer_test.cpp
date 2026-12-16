// When a draw may keep a texture slot's answer (runtime/gpu/vulkan/texture_answer.h):
// the rule alone, with no device. The rest of the proof is in the cache's own
// code, which this test reads along with:
//
//   * Upload of a fetch it already names does, besides answering, three things:
//     marks the image bound in the frame (lastBound) and animates it once a
//     frame, marks it bound in the segment (boundSegment), and calls
//     RefreshIfChanged -- which in the frame's second and later asks only
//     queues a texture seen rewritten for the segment's re-read.
//   * A new frame, an image let go and MemoryWritten move the epoch, so an
//     answer does not survive them. The end of a segment does not: BoundAgain
//     does the segment's share, and that is all an answer owes it.
//   * A copy's answer and "no texture" are not kept across a segment's end.
#include "gpu/vulkan/texture_answer.h"

#include <cstdio>
#include <string>

namespace
{
    namespace answer = vk::textures::answer;
    using answer::Verdict;

    int g_failures = 0;
    int g_checks = 0;

    void Check(bool ok, const std::string& what)
    {
        g_checks++;
        if (ok) return;
        g_failures++;
        std::printf("FAIL: %s\n", what.c_str());
    }

    const uint32_t kFetch[6] = { 2, 0x1234, 0x40000, 4, 5, 6 };

    answer::Answer Made(const answer::Moment& at, uint64_t id = 7, uint32_t copyScale = 0)
    {
        answer::Answer a{};
        std::copy(kFetch, kFetch + 6, a.fetch);
        a.id = id;
        a.epoch = at.epoch;
        a.resolveEpoch = at.resolveEpoch;
        a.segment = at.segment;
        a.copyScale = copyScale;
        a.valid = true;
        return a;
    }
}

int main()
{
    const answer::Moment now{ 10, 3, 5 };
    const answer::Answer held = Made(now);

    // The same segment: kept, with or without the switch.
    Check(answer::Judge(held, kFetch, now, false) == Verdict::Keep, "same segment, switch off: kept");
    Check(answer::Judge(held, kFetch, now, true) == Verdict::Keep, "same segment, switch on: kept");

    // The next segment of the frame.
    const answer::Moment next{ 10, 3, 6 };
    Check(answer::Judge(held, kFetch, next, false) == Verdict::Lookup, "next segment, switch off: looked up");
    Check(answer::Judge(held, kFetch, next, true) == Verdict::KeepAndRebind,
          "next segment, switch on: kept and bound again");
    Check(answer::Judge(held, kFetch, { 10, 3, 500 }, true) == Verdict::KeepAndRebind,
          "many segments later in the frame: kept and bound again");

    // What does end an answer, in either mode: a new frame or memory written or an image let go
    // (the epoch), a resolve, other dwords, nothing held.
    for (bool on : { false, true })
    {
        const char* mode = on ? "switch on" : "switch off";
        Check(answer::Judge(held, kFetch, { 11, 3, 5 }, on) == Verdict::Lookup,
              std::string("epoch moved, same segment, ") + mode);
        Check(answer::Judge(held, kFetch, { 11, 3, 6 }, on) == Verdict::Lookup,
              std::string("epoch moved, next segment, ") + mode);
        Check(answer::Judge(held, kFetch, { 10, 4, 5 }, on) == Verdict::Lookup,
              std::string("resolve epoch moved, same segment, ") + mode);
        Check(answer::Judge(held, kFetch, { 10, 4, 6 }, on) == Verdict::Lookup,
              std::string("resolve epoch moved, next segment, ") + mode);
        uint32_t other[6];
        std::copy(kFetch, kFetch + 6, other);
        other[5] ^= 1;
        Check(answer::Judge(held, other, now, on) == Verdict::Lookup, std::string("other dwords, ") + mode);
        other[5] ^= 1;
        other[0] ^= 0x80000000u;
        Check(answer::Judge(held, other, next, on) == Verdict::Lookup, std::string("other first dword, ") + mode);
        answer::Answer none{};
        Check(answer::Judge(none, kFetch, now, on) == Verdict::Lookup, std::string("nothing held, ") + mode);
        answer::Answer invalid = held;
        invalid.valid = false;
        Check(answer::Judge(invalid, kFetch, now, on) == Verdict::Lookup, std::string("invalid, ") + mode);
    }

    // A copy's answer and "no texture" last the segment, not its end.
    const answer::Answer copy = Made(now, 9, 2);
    Check(answer::Judge(copy, kFetch, now, true) == Verdict::Keep, "a copy's answer is kept within the segment");
    Check(answer::Judge(copy, kFetch, next, true) == Verdict::Lookup, "a copy's answer is looked up in the next segment");
    const answer::Answer nothing = Made(now, 0, 0);
    Check(answer::Judge(nothing, kFetch, now, true) == Verdict::Keep, "no texture is kept within the segment");
    Check(answer::Judge(nothing, kFetch, next, true) == Verdict::Lookup, "no texture is looked up in the next segment");

    // Rebinding moves the segment on, so the next draw of it keeps without another call.
    answer::Answer moving = held;
    Check(answer::Judge(moving, kFetch, next, true) == Verdict::KeepAndRebind, "first draw of the segment rebinds");
    moving.segment = next.segment;
    Check(answer::Judge(moving, kFetch, next, true) == Verdict::Keep, "the second draw of the segment only keeps");

    std::printf("texture-answer: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}

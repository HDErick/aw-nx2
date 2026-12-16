#pragma once
// When a draw may keep the answer an earlier draw got for a texture slot
// instead of asking the texture cache again (TexturesFor, renderer_draw.cpp):
// the rule alone, with no device (tests/texture_answer_test.cpp).
//
// An answer is the id vk::textures::Upload gave for six fetch dwords. Asked
// again it gives the same id, and has nothing more to do, until one of these
// moves:
//   * the epoch: a new frame (lastBound for eviction, Animate and the frame's
//     one look at whether the memory changed are all owed again), an image let
//     go (Unname) or memory the guest or a copy wrote (MemoryWritten);
//   * the resolve epoch: a resolve may have changed what a copy answers.
// What an asking owes the segment, and nothing else of what it does, is
//   * boundSegment, which BoundInThisSegment reads to see whether a copy about
//     to overwrite memory is a texture this segment's draws still sample; and
//   * a place on the segment's list of textures to read again, for one the
//     title has been seen to rewrite (RefreshIfChanged's queueForSegment).
// Both are what vk::textures::BoundAgain does, and it does only those, so an
// answer is kept across a segment's end as long as the first bind of it in each
// later segment calls it. That is why the end of a segment does not move the
// epoch (EndSegment) and why the segment is a field of its own.
//
// Not kept across a segment's end:
//   * a copy's answer (copyScale): Adopt's entry for a resolve's view is made
//     where the lookup is, and nothing here has shown it owes the segment
//     nothing;
//   * no answer (id 0): a texture that found no room asks again in the frame
//     (texture_room.h), and an unreadable one is not worth the doubt.
#include <cstdint>
#include <cstring>

namespace vk::textures::answer
{
    struct Moment
    {
        uint64_t epoch, resolveEpoch, segment;
    };

    struct Answer
    {
        uint32_t fetch[6];
        uint64_t id, epoch, resolveEpoch, segment;
        uint32_t copyScale;   // the scale of the resolve's copy bound, 0 for none
        bool valid;
    };

    enum class Verdict
    {
        Lookup,          // ask the cache
        Keep,            // this answer, as in this segment's earlier draws
        KeepAndRebind,   // this answer, and BoundAgain(id) for the segment
    };

    inline Verdict Judge(const Answer& held, const uint32_t (&fetch)[6], const Moment& now,
                         bool acrossSegments)
    {
        if (!held.valid || held.epoch != now.epoch || held.resolveEpoch != now.resolveEpoch ||
            std::memcmp(held.fetch, fetch, sizeof held.fetch) != 0)
            return Verdict::Lookup;
        if (held.segment == now.segment) return Verdict::Keep;
        if (acrossSegments && !held.copyScale && held.id) return Verdict::KeepAndRebind;
        return Verdict::Lookup;
    }
}

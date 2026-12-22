// How a job of Advanced Warfare's campaign takes a lock on the worker the
// database thread waits for (aw_gate_job.cpp, where the stall is described).
//
// The title puts its first job worker and its database thread on one hardware
// thread, 1, and has them take turns by an event, the gate: the worker opens
// it while it has nothing to do and closes it before it runs a job, and the
// database thread, after every block it reads, waits at it for as long as it
// takes. The title's own wait on that hardware thread (sub_825C2790) opens
// the gate, sleeps a moment and closes it again. A wait for a critical
// section does not, and when the lock's owner is itself waiting for the
// database thread the worker does not open the gate again.
//
// So on that hardware thread the lock is tried and not waited for, and
// between two tries the worker waits the title's moment, which opens the
// gate. The job then runs as the title wrote it, with the lock already its
// thread's. On every other hardware thread nothing changes: the title's code
// sets the gate only on hardware thread 1.
//
// No title's memory is touched here: the rule runs on a PC with a lock and
// threads of its own (tests/gate_job_test.cpp).
#pragma once

#include <cstdint>

namespace aw::gate_job
{
    constexpr uint32_t kGatedProcessor = 1;    // the hardware thread the database thread shares

    // Runs `job` on the hardware thread `processor`. On the gated one the
    // lock is taken first by `tryEnter`, with `moment` between two tries, and
    // given back by `leave` after the job; the answer is how many moments it
    // waited. Elsewhere the job runs alone and the answer is 0.
    template<class TryEnter, class Leave, class Moment, class Job>
    unsigned Run(uint32_t processor, TryEnter&& tryEnter, Leave&& leave, Moment&& moment, Job&& job)
    {
        if (processor != kGatedProcessor)
        {
            job();
            return 0;
        }
        unsigned moments = 0;
        while (!tryEnter())
        {
            moment();
            ++moments;
        }
        job();
        leave();
        return moments;
    }
}

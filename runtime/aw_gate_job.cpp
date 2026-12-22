// Advanced Warfare's campaign: the Lua collection job does not wait for the
// menus' lock with the database thread's gate shut.
//
// A Save and Quit sometimes stopped on the loading screen for good (4 of 116
// runs on the Switch). One such run's thread dump shows a cycle made of the
// title's own objects, and of nothing this runtime adds:
//
//   * The main thread is in the menus' Lua with their lock held (critical
//     section 43 of the title's table, 844AEE34) and asks for an asset the
//     database thread has not loaded yet. It waits for it in the title's
//     loop: a remote screen update, a millisecond's sleep, again.
//   * The database thread, after each block it reads, sets the workers'
//     event, yields, and -- being on hardware thread 1 -- waits without a
//     limit for the gate (sub_8241FF70). It holds critical section 32 of the
//     same table, which the thread closing the loading movie waits for.
//   * The gate is opened by one thread only, the job worker on that hardware
//     thread: it sets it when it has no job and clears it before it runs one
//     (sub_825E1870).
//   * That worker is in job 34, the menus' Lua collection (sub_821C8D78),
//     which the main thread queues once a frame, and the job's first act is
//     to wait for the menus' lock.
//
// Nothing in that needs the Switch: the same four states on the console are
// the same stall, and no rule of its kernel would end them. What the console
// has is that they are unlikely there. The job goes to whichever of three
// workers takes it first; the other two have a hardware thread each, while
// this one shares its own with the database thread, which is busy exactly
// when the main thread can be waiting for it, and it clears the gate and
// yields before it looks for a job. Here every thread of the title has a core
// to run on or waits for one like any other, and that worker is as likely to
// take the job as the other two.
//
// The title has a way for a job on that hardware thread to wait: sub_825C2790
// opens the gate, sleeps a moment and closes it. Its jobs use it; a wait for a
// critical section cannot. So on hardware thread 1 this job takes the menus'
// lock by trying it, with that moment between two tries (aw_gate_job.h), and
// then runs as the title wrote it: its own entry of the lock is a second one
// by the thread that has it. The database thread goes on as it does beside an
// idle worker, the main thread gets its asset and gives the lock back, and
// the collection runs then. On the other workers the job is untouched.
//
// Only this job is known to wait for a lock there, and only it is changed.
// The multiplayer executable has the same engine and no entry in title.h.
#include <ppc_recomp_shared.h>
#include "title.h"
#include "guest.h"
#include "log.h"
#include "aw_gate_job.h"

#ifdef T_LUI_CollectJob

GUEST_HOOK(T_LUI_CollectJob)
{
    constexpr uint32_t kProcessorOffset = 268;      // KPCR.CurrentProcessorNumber, as the title reads it
    constexpr unsigned kWorthALine = 100;           // moments: a tenth of a second and more

    const uint64_t argument = ctx.r3.u64;
    const uint64_t caller = ctx.lr;
    const unsigned moments = aw::gate_job::Run(*GuestPtr<uint8_t>(ctx.r13.u32 + kProcessorOffset),
        [&] {
            ctx.r3.u64 = T_CRITSECT_LUI;
            GUEST_FUNC(T_Sys_TryEnterCriticalSection)(ctx, base);
            return ctx.r3.u32 != 0;
        },
        [&] {
            ctx.r3.u64 = T_CRITSECT_LUI;
            GUEST_FUNC(T_Sys_LeaveCriticalSection)(ctx, base);
        },
        [&] { GUEST_FUNC(T_Job_WaitAMoment)(ctx, base); },
        [&] {
            ctx.r3.u64 = argument;
            ctx.lr = caller;
            GUEST_ORIG(T_LUI_CollectJob)(ctx, base);
        });
    if (moments >= kWorthALine)
        LOGI("lui: the collection job waited %u moments for the menus' lock with the database thread's gate open",
             moments);
}

#endif

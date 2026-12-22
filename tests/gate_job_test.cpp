// The rule a job of Advanced Warfare's campaign takes a lock by on the worker
// the database thread waits for (runtime/aw_gate_job.h), checked on a PC with
// a lock, a gate and threads made here: no title's memory is read.
//
//   * Three threads set up as the stall's were -- the lock's owner waiting
//     for the database thread, that one waiting at the gate after every
//     block, the job on hardware thread 1 wanting the lock -- finish when the
//     job takes the lock by the rule.
//   * The same three with the job waiting for the lock as the title's does
//     do not finish until the gate is opened by hand: the cycle is the
//     model's, and the first check is not passing on timing.
//   * The job runs once with the lock held, and the lock is free afterwards.
//   * On any other hardware thread the job runs as the title wrote it: the
//     lock is not tried and no moment is waited.

// The checks build as Release by default (tests/CMakeLists.txt), which defines
// NDEBUG: without this every assert below would compile to nothing.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "aw_gate_job.h"

#include <atomic>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <thread>

using namespace aw::gate_job;
using namespace std::chrono_literals;

namespace
{
    // The title's gate: an event that stays set until it is cleared.
    class Gate
    {
    public:
        void Set()
        {
            { std::lock_guard<std::mutex> hold(mutex_); open_ = true; }
            changed_.notify_all();
        }
        void Reset() { std::lock_guard<std::mutex> hold(mutex_); open_ = false; }
        void Wait()
        {
            std::unique_lock<std::mutex> hold(mutex_);
            changed_.wait(hold, [this] { return open_; });
        }

    private:
        std::mutex mutex_;
        std::condition_variable changed_;
        bool open_ = false;
    };

    // The three threads of the stall. `job` is what the worker runs once the
    // owner has the lock; the answer is whether all three were done within
    // `limit`. With `openByHand` the gate is then set for good, which lets
    // threads that were stuck finish, and they are joined either way.
    struct Stall
    {
        static constexpr int kBlocks = 8;      // what the database thread reads, a gate wait after each

        Gate gate;
        std::recursive_mutex lock;             // a critical section: its owner may enter it again
        std::atomic<bool> owned{ false };
        std::atomic<bool> loaded{ false };
        std::atomic<int> done{ 0 };

        // The title's moment on hardware thread 1: the gate open while it sleeps.
        void Moment()
        {
            gate.Set();
            std::this_thread::sleep_for(1ms);
            gate.Reset();
        }

        template<class Job>
        bool Play(Job&& job, std::chrono::milliseconds limit, bool openByHand)
        {
            std::thread owner([this] {
                lock.lock();
                owned = true;
                while (!loaded) std::this_thread::sleep_for(1ms);   // the asset it asked for
                lock.unlock();
                ++done;
            });
            std::thread database([this] {
                for (int block = 0; block < kBlocks; ++block) gate.Wait();
                loaded = true;
                ++done;
            });
            std::thread worker([this, &job] {
                while (!owned) std::this_thread::yield();
                job();
                ++done;
            });

            const auto until = std::chrono::steady_clock::now() + limit;
            while (done < 3 && std::chrono::steady_clock::now() < until) std::this_thread::sleep_for(1ms);
            const bool finished = done == 3;
            if (!finished && !openByHand)
            {
                // Stuck threads cannot be joined: say so and leave.
                std::puts("gate job: the three threads did not finish");
                std::fflush(stdout);
                std::_Exit(1);
            }
            if (openByHand) gate.Set();
            owner.join();
            database.join();
            worker.join();
            return finished;
        }
    };
}

int main()
{
    // ---- the stall's three threads, the job by the rule ----------------------
    {
        Stall stall;
        int held = 0, collected = 0;
        unsigned moments = 0;
        const bool finished = stall.Play([&] {
            moments = Run(kGatedProcessor,
                [&] { if (!stall.lock.try_lock()) return false; ++held; return true; },
                [&] { --held; stall.lock.unlock(); },
                [&] { stall.Moment(); },
                [&] {
                    stall.lock.lock();                 // the title's job takes it itself
                    assert(held == 1);                 // and it was the job's thread's already
                    ++collected;
                    stall.lock.unlock();
                });
        }, 10000ms, false);
        assert(finished);
        assert(collected == 1);
        assert(held == 0);
        assert(moments > 0);                           // the owner had the lock: it was waited for
        assert(stall.loaded);
        assert(stall.lock.try_lock());                 // free afterwards
        stall.lock.unlock();
    }

    // ---- the same three, the job as the title wrote it ------------------------
    {
        Stall stall;
        int collected = 0;
        const bool finished = stall.Play([&] {
            stall.lock.lock();
            ++collected;
            stall.lock.unlock();
        }, 300ms, true);
        assert(!finished);                             // nothing opened the gate
        assert(collected == 1);                        // it ran once the gate was opened by hand
    }

    // ---- what the rule calls, and in which order ------------------------------
    {
        // Another hardware thread: the job alone.
        for (uint32_t processor : { 0u, 2u, 3u, 4u, 5u })
        {
            int tries = 0, leaves = 0, moments = 0, ran = 0;
            const unsigned waited = Run(processor,
                [&] { ++tries; return true; }, [&] { ++leaves; }, [&] { ++moments; }, [&] { ++ran; });
            assert(waited == 0 && ran == 1 && tries == 0 && leaves == 0 && moments == 0);
        }
        // The gated one, the lock free: taken at the first try, no moment.
        {
            int tries = 0, leaves = 0, moments = 0, ran = 0;
            const unsigned waited = Run(kGatedProcessor,
                [&] { ++tries; return true; }, [&] { assert(ran == 1); ++leaves; }, [&] { ++moments; },
                [&] { assert(tries == 1 && leaves == 0); ++ran; });
            assert(waited == 0 && ran == 1 && tries == 1 && leaves == 1 && moments == 0);
        }
        // The gated one, the lock busy for three tries: a moment after each.
        {
            int tries = 0, leaves = 0, moments = 0, ran = 0;
            const unsigned waited = Run(kGatedProcessor,
                [&] { return ++tries > 3; }, [&] { ++leaves; },
                [&] { assert(ran == 0 && moments == tries - 1); ++moments; },
                [&] { assert(tries == 4 && moments == 3); ++ran; });
            assert(waited == 3 && ran == 1 && tries == 4 && leaves == 1 && moments == 3);
        }
    }

    std::puts("gate job: all checks passed");
    return 0;
}

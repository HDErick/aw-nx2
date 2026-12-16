// The console script's clock (runtime/console_queue.cpp). console::Pump asks
// Elapsed() before any Take or RunNow has been made, and "Unlock everything"
// (campaign_unlock.h) sends its line at 22 s on that clock: it must start at
// that first ask, not at the machine's boot.
#include "campaign_unlock.h"
#include "console_queue.h"

#include <chrono>
#include <cstdio>
#include <thread>

static int failures = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #x); failures++; } } while (0)

int main()
{
    const double first = console::Elapsed();
    CHECK(first >= 0.0 && first < 0.25);

    bool sent = false;
    CHECK(campaign_unlock::Due(true, sent, first) == nullptr);
    CHECK(!sent);

    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    CHECK(console::Elapsed() >= first);

    std::printf(failures ? "console-clock-test: %d failed\n" : "console-clock-test: all passed\n", failures);
    return failures ? 1 : 0;
}

// See loading_progress.h.
#include "loading_progress.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <map>
#include <mutex>
#include <string>

namespace
{
    using Clock = std::chrono::steady_clock;

    struct Zone
    {
        uint64_t size = 0;
        uint64_t reached = 0;
    };

    std::mutex g_lock;
    std::map<std::string, Zone> g_zones;
    Clock::time_point g_lastRead{};
    bool g_any = false;

    bool IsZone(const char* name)
    {
        const size_t length = std::strlen(name);
        return length > 3 && (std::strcmp(name + length - 3, ".ff") == 0 || std::strcmp(name + length - 3, ".FF") == 0);
    }
}

void loading::Read(const char* name, uint64_t size, uint64_t end)
{
    if (!name || !size || !IsZone(name)) return;
    const auto now = Clock::now();
    std::lock_guard lock(g_lock);
    if (g_any && now - g_lastRead > std::chrono::seconds(3)) g_zones.clear();
    Zone& zone = g_zones[name];
    zone.size = size;
    zone.reached = std::max(zone.reached, std::min(end, size));
    g_lastRead = now;
    g_any = true;
}

loading::Progress loading::Now()
{
    Progress progress;
    std::lock_guard lock(g_lock);
    if (!g_any) return progress;
    uint64_t total = 0, done = 0;
    for (const auto& [name, zone] : g_zones)
    {
        total += zone.size;
        done += zone.reached;
    }
    progress.active = Clock::now() - g_lastRead < std::chrono::milliseconds(1500);
    progress.fraction = total ? float(double(done) / double(total)) : 0.0f;
    progress.zones = uint32_t(g_zones.size());
    return progress;
}

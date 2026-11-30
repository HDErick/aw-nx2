// See loading_progress.h.
#include "loading_progress.h"
#include "log.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <mutex>
#include <string>

namespace
{
    using Clock = std::chrono::steady_clock;

    struct File
    {
        uint64_t size = 0;
        uint64_t reached = 0;
    };

    std::atomic<bool> g_ended{ false };
    std::mutex g_lock;
    std::map<std::string, File> g_files;
    uint64_t g_bytes = 0;
    uint64_t g_remembered = 0;   // the last start-up's bytes, 0: not known
    bool g_read = false;
    Clock::time_point g_lastRead{};

    const char* MemoryFile() { return std::getenv("MW2_LOADING_FILE"); }

    void Remember()
    {
        const char* path = MemoryFile();
        if (!path) return;
        if (FILE* file = std::fopen(path, "r"))
        {
            unsigned long long bytes = 0;
            if (std::fscanf(file, "%llu", &bytes) == 1) g_remembered = bytes;
            std::fclose(file);
        }
    }
}

void loading::Read(const char* name, uint64_t size, uint64_t end, uint64_t bytes)
{
    if (g_ended.load(std::memory_order_relaxed) || !name) return;
    std::lock_guard lock(g_lock);
    if (g_ended.load(std::memory_order_relaxed)) return;
    if (!g_read)
    {
        g_read = true;
        Remember();
    }
    g_bytes += bytes;
    if (size)
    {
        File& file = g_files[name];
        file.size = size;
        file.reached = std::max(file.reached, std::min(end, size));
    }
    g_lastRead = Clock::now();
}

loading::Progress loading::Now()
{
    Progress progress;
    std::lock_guard lock(g_lock);
    progress.ended = g_ended.load(std::memory_order_relaxed);
    progress.started = g_read;
    if (!g_read) return progress;
    progress.bytes = g_bytes;
    progress.idleSeconds = std::chrono::duration<double>(Clock::now() - g_lastRead).count();
    if (g_remembered)
        progress.fraction = float(std::min(0.99, double(g_bytes) / double(g_remembered)));
    else
    {
        uint64_t total = 0, done = 0;
        for (const auto& [name, file] : g_files)
        {
            total += file.size;
            done += file.reached;
        }
        progress.fraction = total ? float(std::min(0.99, double(done) / double(total))) : 0.0f;
    }
    return progress;
}

void loading::End()
{
    std::lock_guard lock(g_lock);
    if (g_ended.exchange(true)) return;
    if (const char* path = MemoryFile(); path && g_bytes)
    {
        if (FILE* file = std::fopen(path, "w"))
        {
            std::fprintf(file, "%llu\n", (unsigned long long)g_bytes);
            std::fclose(file);
        }
    }
    LOGI("loading: the start-up read %llu MB (%llu MB the time before)", (unsigned long long)(g_bytes >> 20),
         (unsigned long long)(g_remembered >> 20));
    g_files.clear();
}

bool loading::Ended() { return g_ended.load(std::memory_order_relaxed); }

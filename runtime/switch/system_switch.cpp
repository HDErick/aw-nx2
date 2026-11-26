// The rest of what the runtime needs from Horizon: the start, the end, the
// applet's messages, the window and the network.
#include "horizon.h"
#include "../log.h"
#include "../run.h"
#include "../online/service.h"

#include <switch.h>
#include <arpa/inet.h>
#include <pthread.h>
#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <vector>

namespace
{
    std::atomic<bool> g_running{ true };
    std::atomic<bool> g_focus{ true };
    bool g_sockets = false;
    bool g_nifm = false;

    // Where the game's files, its switches and its logs are kept.
    constexpr const char* kHome = "sdmc:/aw-nx";
    // The title the launcher is to start next (horizon::HandOver).
    constexpr const char* kNextTitleFile = "sdmc:/aw-nx/next.txt";

    // mw2::Run runs the title's main thread on the thread that calls it, and
    // the recompiled code keeps its frames on the host stack: a Linux main
    // thread has 8 MB, and the first thread Horizon gives a program far less.
    constexpr size_t kGuestStack = 32u << 20;

    struct RunArguments
    {
        int argc;
        char** argv;
        int result;
    };

    void* RunGuest(void* raw)
    {
        auto* run = static_cast<RunArguments*>(raw);
        run->result = mw2::Run(run->argc, run->argv);
        return nullptr;
    }

    // The clocks the game runs at. An application gets 1020 MHz of CPU and, in
    // the hand, 307.2 to 460.8 MHz of GPU: the recompiled title's main and
    // render threads are each a core's work, and the menus alone came to 36
    // frames a second. These are rates of the console's own tables -- the CPU's
    // boost rate, the GPU's highest (921.6 MHz; 768 is its docked one) -- and
    // the system's are put back at exit. In a level the graphics chip is the
    // limit, and its frame follows its clock.
    struct Clock
    {
        PcvModuleId module;
        const char* name;
        const char* setting;
        u32 standard;           // MHz, unless the setting says otherwise
        ClkrstSession session{};
        u32 before = 0, wanted = 0;
        bool open = false;
    };
    Clock g_clocks[] = {
        { PcvModuleId_CpuBus, "CPU", "MW2_CPU_MHZ", 1785 },
        { PcvModuleId_GPU, "GPU", "MW2_GPU_MHZ", 922 },
        { PcvModuleId_EMC, "memory", "MW2_EMC_MHZ", 1600 },
    };
    std::atomic<bool> g_clocksSet{ false };
    u64 g_clockCheck = 0;

    u32 WantedMhz(const Clock& clock)
    {
        const char* text = std::getenv(clock.setting);
        const long mhz = text ? std::strtol(text, nullptr, 10) : 0;
        return mhz > 0 ? u32(mhz) : clock.standard;
    }

    // What the system put back -- after sleep, or the console docked or
    // taken out -- is set again, at most once every two seconds.
    void KeepClocks()
    {
        if (!g_clocksSet.load(std::memory_order_relaxed)) return;
        const u64 now = armGetSystemTick();
        if (now - g_clockCheck < armNsToTicks(2000000000ull)) return;
        g_clockCheck = now;
        for (Clock& clock : g_clocks)
        {
            u32 hz = 0;
            if (!clock.open || R_FAILED(clkrstGetClockRate(&clock.session, &hz))) continue;
            if (hz + 1000000 < clock.wanted)
            {
                clkrstSetClockRate(&clock.session, clock.wanted);
                LOGI("clocks: the system had the %s at %.1f MHz; %.1f again", clock.name, hz / 1e6,
                     clock.wanted / 1e6);
            }
        }
    }
}

void horizon::ApplyDefaults()
{
    mkdir("sdmc:/aw-nx/cache", 0777);
    // Overwrite 0: a line in .env (settings::Load) is already set and wins.
    setenv("MW2_PIPELINE_CACHE", "sdmc:/aw-nx/cache/pipeline.vkcache", 0);
    setenv("MW2_SHADER_CACHE", "sdmc:/aw-nx/cache/shaders.bin", 0);
    // NVK compiles a pipeline in tens to hundreds of milliseconds on these
    // cores; at its first draw, a level's first frames stop for minutes.
    setenv("MW2_ASYNC_PIPELINES", "1", 0);
    // The graphics chip is the limit in a level: the title's depth of field,
    // glow, veil, chromatic aberration and distortion are 13% of its frame
    // (gpu/d3d_hooks.cpp). MW2_POST=full keeps them.
    setenv("MW2_POST", "light", 0);
    // The title's 2x and 4x surfaces at one sample, as on Android; every
    // figure in docs/switches.md was taken so. MW2_NO_MSAA=0 multisamples.
    setenv("MW2_NO_MSAA", "1", 0);
    // Horizon has no memory watch (gpu/memory_watch.cpp), so the 512 MB
    // shadow of guest memory behind the frame arena was never read; it was a
    // sixth of the heap, and a level ran out of the rest. Vertices stay in the
    // guest's byte order, as they were with the shadow, so the shaders and
    // both caches are unchanged: MW2_HOST_ORDER=1 has the copy exchange them.
    setenv("MW2_NO_SHADOW", "1", 0);
    setenv("MW2_HOST_ORDER", "0", 0);
#if !defined(AW_TITLE_MP)
    // .env is the multiplayer's as well (the launcher writes one for both);
    // the campaign plays with no network, as the Android app's does.
    for (const char* name : { "MW2_NETWORK", "MW2_SERVER", "MW2_SERVER_PASSWORD", "MW2_LIVE", "MW2_BOTS" })
        unsetenv(name);
#endif
    LOGI("switch: pipeline cache %s, shader cache %s, async pipelines %s, post effects %s, no MSAA %s, no shadow %s,"
         " host-order vertices %s",
         std::getenv("MW2_PIPELINE_CACHE"), std::getenv("MW2_SHADER_CACHE"), std::getenv("MW2_ASYNC_PIPELINES"),
         std::getenv("MW2_POST"), std::getenv("MW2_NO_MSAA"), std::getenv("MW2_NO_SHADOW"),
         std::getenv("MW2_HOST_ORDER"));
}

void horizon::SetClocks()
{
    const char* setting = std::getenv("MW2_CLOCKS");
    if ((setting && setting[0] == '0') || g_clocksSet.load()) return;
    if (R_FAILED(clkrstInitialize()))
    {
        LOGW("clocks: clkrst is not available; the system's clocks stay");
        return;
    }
    char line[160];
    int at = 0;
    for (Clock& clock : g_clocks)
    {
        if (R_FAILED(clkrstOpenSession(&clock.session, clock.module, 3))) continue;
        clock.open = true;
        clkrstGetClockRate(&clock.session, &clock.before);
        clock.wanted = WantedMhz(clock) * 1000000u;
        u32 now = 0;
        if (R_SUCCEEDED(clkrstSetClockRate(&clock.session, clock.wanted)))
            clkrstGetClockRate(&clock.session, &now);
        // A rate between two of the table's lands on one of them: that is what is kept.
        if (now) clock.wanted = now;
        at += std::snprintf(line + at, sizeof line - size_t(at), "%s%s %.1f -> %.1f MHz", at ? ", " : "",
                            clock.name, clock.before / 1e6, now / 1e6);
    }
    g_clocksSet.store(true);
    g_clockCheck = armGetSystemTick();
    LOGI("clocks: %s (%s)", line, Docked() ? "docked" : "handheld");
}

void horizon::RestoreClocks()
{
    if (!g_clocksSet.exchange(false)) return;
    for (Clock& clock : g_clocks)
        if (clock.open)
        {
            if (clock.before) clkrstSetClockRate(&clock.session, clock.before);
            clkrstCloseSession(&clock.session);
            clock.open = false;
        }
    clkrstExit();
}

void horizon::Initialise(int, char**)
{
    // The LAN service's sockets. Without a network it still starts; a game
    // then finds no one.
    g_sockets = R_SUCCEEDED(socketInitializeDefault());
    g_nifm = R_SUCCEEDED(nifmInitialize(NifmServiceType_User));
    // A game is not a menu left alone: no dimming, no sleeping, while it runs.
    appletSetMediaPlaybackState(true);
}

void horizon::StartRecording()
{
    // The system keeps video of what an application draws only when asked:
    // the capture button's clips and SysDVR's stream both need it. The
    // recorder takes 96 MB, which MW2_NO_RECORDING=1 keeps for the game.
    static bool started = false;
    if (started) return;
    started = true;
    const char* noRecording = std::getenv("MW2_NO_RECORDING");
    if (noRecording && noRecording[0] == '1') return;
    const Result rc = appletInitializeGamePlayRecording();
    if (R_SUCCEEDED(rc)) appletSetGamePlayRecordingState(true);
    LOGI("recording: %s (result %08X)", R_SUCCEEDED(rc) ? "the system may capture video" : "unavailable", unsigned(rc));
}

void horizon::Shutdown()
{
    appletSetMediaPlaybackState(false);
    if (g_nifm) nifmExit();
    if (g_sockets) socketExit();
}

bool horizon::Pump()
{
    if (!appletMainLoop()) g_running.store(false, std::memory_order_relaxed);
    g_focus.store(appletGetFocusState() == AppletFocusState_InFocus, std::memory_order_relaxed);
    KeepClocks();
    return g_running.load(std::memory_order_relaxed);
}

bool horizon::Running() { return g_running.load(std::memory_order_relaxed); }
bool horizon::InFocus() { return g_focus.load(std::memory_order_relaxed); }

void* horizon::Window() { return nwindowGetDefault(); }

// 720p docked as well as in the hand: the dock scales it to the television,
// and the GPU has nothing to spare for 1080p.
void horizon::ScreenSize(uint32_t& width, uint32_t& height)
{
    width = 1280;
    height = 720;
}

bool horizon::Docked() { return appletGetOperationMode() == AppletOperationMode_Console; }

bool horizon::NetworkAddress(uint32_t& address, uint32_t& netmask)
{
    if (!g_nifm) return false;
    u32 current = 0, mask = 0, gateway = 0, dns1 = 0, dns2 = 0;
    if (R_FAILED(nifmGetCurrentIpConfigInfo(&current, &mask, &gateway, &dns1, &dns2)) || !current) return false;
    address = ntohl(current);
    netmask = ntohl(mask);
    return true;
}

uint64_t horizon::ThreadCpuNanoseconds()
{
    // Sub-id -1: the thread's time summed over every core.
    u64 ticks = 0;
    if (R_FAILED(svcGetInfo(&ticks, InfoType_ThreadTickCount, CUR_THREAD_HANDLE, UINT64_MAX))) return 0;
    return armTicksToNs(ticks);
}

void horizon::RestartProgram()
{
    // Under hbloader the application is another title's, taken over: started
    // again, it would be that game rather than this program.
    if (!envIsNso() || appletGetAppletType() != AppletType_Application) return;
    std::fflush(nullptr);
    const Result rc = appletRestartProgram(nullptr, 0);
    LOGW("the application could not be restarted (result %08X)", unsigned(rc));
}

void horizon::HandOver(const char* xex)
{
    if (FILE* file = std::fopen(kNextTitleFile, "w"))
    {
        std::fprintf(file, "%s\n", xex);
        std::fclose(file);
    }
    else LOGW("next title: cannot write %s", kNextTitleFile);
    std::fflush(nullptr);

#if defined(AW_TITLE_MP)
    const bool same = std::strcmp(xex, "default_mp.xex") == 0;
#else
    const bool same = std::strcmp(xex, "default.xex") == 0;
#endif
    const bool multiplayer = std::strcmp(xex, "default_mp.xex") == 0;
    const char* dialog = same ? "Advanced Warfare has to start again."
                       : multiplayer ? "Advanced Warfare closes to start its multiplayer."
                                     : "Advanced Warfare closes to start its campaign.";
    char details[512];
    std::snprintf(details, sizeof details,
                  "%s\n\nOpen Advanced Warfare from the Homebrew Menu again (hold R while starting a game) and it "
                  "carries on %s.",
                  dialog, same ? "where it left off" : multiplayer ? "in multiplayer" : "in the campaign");
    ErrorApplicationConfig config;
    if (R_SUCCEEDED(errorApplicationCreate(&config, dialog, details))) errorApplicationShow(&config);
}

// Steam is the PC's. service.cpp asks for it only when told to; here there is
// nothing to make, and nothing to enter.
std::unique_ptr<online::Service> online::MakeSteam() { return nullptr; }
bool online::EnterSteamNamespace(int&) { return true; }

// Every way out -- main returning, exit(), _exit() -- comes here. libnx would
// go back to hbloader, which carries on in this process with every other thread
// still running the game; the whole process ends instead.
extern "C" void aw_nx_report_exit(const char* how, int code);

extern "C" [[noreturn]] void __libnx_exit(int code)
{
    aw_nx_report_exit("exit", code);
    std::fflush(nullptr);
    svcExitProcess();
    __builtin_unreachable();
}

// abort() and an exception nobody caught: newlib's abort raises a signal no
// one handles and goes straight to _exit, which says nothing.
extern "C" [[noreturn]] void abort(void) noexcept
{
    aw_nx_report_exit("abort()", 134);
    std::fflush(nullptr);
    svcExitProcess();
    __builtin_unreachable();
}

namespace
{
    [[noreturn]] void Terminate()
    {
        const char* what = "std::terminate";
#if defined(__cpp_exceptions)
        static char text[256];
        if (const std::exception_ptr pending = std::current_exception())
        {
            try { std::rethrow_exception(pending); }
            catch (const std::exception& e)
            {
                std::snprintf(text, sizeof text, "uncaught exception: %s", e.what());
                what = text;
            }
            catch (...) { what = "uncaught exception of an unknown type"; }
        }
#endif
        aw_nx_report_exit(what, 134);
        std::fflush(nullptr);
        svcExitProcess();
        __builtin_unreachable();
    }
}

int main(int argc, char** argv)
{
    std::set_terminate(&Terminate);
    horizon::Initialise(argc, argv);
    chdir(kHome);

    // As a development run is started on a desktop: the image and the game's
    // folder. Arguments from the loader replace them, for a test of another layout.
#if defined(AW_TITLE_TU17)
    static char name[] = "awmp17";
#elif defined(AW_TITLE_MP)
    static char name[] = "awmp";
#else
    static char name[] = "aw";
#endif
#if defined(AW_TITLE_MP)
    static char image[] = "sdmc:/aw-nx/game/default_mp.xex";
#else
    static char image[] = "sdmc:/aw-nx/game/default.xex";
#endif
    static char game[] = "sdmc:/aw-nx/game";
    std::vector<char*> args;
    if (argc > 1) args.assign(argv, argv + argc);
    else args = { name, image, game };
    args.push_back(nullptr);
    RunArguments run{ int(args.size() - 1), args.data(), 1 };

    pthread_attr_t attributes;
    pthread_attr_init(&attributes);
    pthread_attr_setstacksize(&attributes, kGuestStack);
    pthread_t thread{};
    if (pthread_create(&thread, &attributes, &RunGuest, &run) != 0)
    {
        std::fprintf(stderr, "[E] the guest's thread (%zu MB stack) could not be started\n", kGuestStack >> 20);
        run.result = 1;
    }
    else pthread_join(thread, nullptr);
    pthread_attr_destroy(&attributes);
    horizon::Shutdown();
    return run.result;
}

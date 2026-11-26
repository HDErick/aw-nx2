// The rest of what the runtime needs from Horizon: the start, the end, the
// applet's messages, the window and the network.
#include "horizon.h"
#include "../log.h"
#include "../run.h"
#include "../online/service.h"

#include <switch.h>
#include <arpa/inet.h>
#include <pthread.h>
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
    static char name[] = "aw";
    static char image[] = "sdmc:/aw-nx/game/default.xex";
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

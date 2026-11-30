// Feeds text into IW4's own console command buffer: the shortest path to a
// level, or to any setting, is to queue the command the menu would have
// queued.
//
//   MW2_CONSOLE="30:map af_caves"          one command, at 30 seconds
//   MW2_CONSOLE="30:map af_caves;45:god"   several, separated by ';'
//
// The time is wall-clock seconds since the runtime started, the same clock
// MW2_INPUT_SCRIPT uses, so the two can be interleaved.
//
// Cbuf_AddText copies the text, so the string only has to survive the call. It
// goes just below the guest stack pointer of whichever thread is pumping --
// memory below r1 belongs to nobody -- with the call made at a stack pointer
// pushed past it, so the callee's own frame cannot reach it.
#include <ppc_recomp_shared.h>
#include "title.h"
#include "guest.h"
#include "log.h"
#include "console.h"
#include "console_queue.h"
#include "bots.h"
#include "diagnostics.h"
#include "match_options.h"

#include <cstring>
#include <string>

void console::Pump(PPCContext& ctx, uint8_t* base)
{
#ifdef T_ClientEndFrame
    match_options::Frame(base);
#endif
    std::string text;
    bool placing = false;
    if (!Take(text, placing)) return;

    // Cbuf_AddText wants a newline-terminated line, the way a .cfg supplies it.
    if (text.back() != '\n') text += '\n';
    if (text.size() > 192) { LOGW("console: \"%s\" is too long", text.c_str()); return; }

    const uint32_t sp = ctx.r1.u32;
    if (sp < 0x1000) { LOGW("console: no guest stack to borrow"); return; }

    const uint32_t scratch = (sp - 0x100) & ~0xFu;
    std::memcpy(base + scratch, text.c_str(), text.size() + 1);

#ifdef T_Cbuf_AddText
    const PPCContext saved = ctx;
    ctx.r1.u64 = (sp - 0x200) & ~0xFull;
    ctx.r3.u64 = 0;                         // localClientNum
    ctx.r4.u64 = scratch;
    GUEST_FUNC(T_Cbuf_AddText)(ctx, base);
    ctx = saved;
#else
    // The title's Cbuf_AddText is not enabled (title.h), so there is no queue to feed.
    LOGW("console: no command queue for the %s", MW2_TITLE_NAME);
    return;
#endif

    if (!placing) LOGI("console: queued \"%.*s\" at %.2f s", int(text.size()) - 1, text.c_str(), Elapsed());
}

// Cbuf_AddText(localClientNum, text): what the menus and the title's own code
// queue for the console; MW2_TRACE_CBUF shows the commands a menu runs. The
// `bots` and `match` lines are the runtime's own (bots.cpp, aw_bots.cpp,
// match_options.cpp) and never reach the title, which has no such commands;
// whatever queued one -- MW2_CONSOLE, a key, the app's console entry -- comes
// through here. Only a title that has bots is hooked here: the others'
// Cbuf_AddText is engine_log.cpp's to trace.
#if (defined(T_SV_BotUserMoves) || defined(T_MatchRules_BotDefaults)) && defined(T_Cbuf_AddText)
GUEST_HOOK(T_Cbuf_AddText)
{
    if (ctx.r4.u32) {
        const char* text = reinterpret_cast<const char*>(base + ctx.r4.u32);
        static const bool traced = diag::Flag("MW2_TRACE_CBUF");
        if (traced) LOGI("cbuf(%u): %s", ctx.r3.u32, text);
        if (bots::ConsoleLine(text)) return;
#ifdef T_ClientEndFrame
        if (match_options::ConsoleLine(text)) return;
#endif
    }
    GUEST_ORIG(T_Cbuf_AddText)(ctx, base);
}
#endif

// Black Ops III has no bots of the runtime's and is built as Modern Warfare 3
// is, whose Cbuf_AddText engine_log.cpp leaves alone: its menus' commands
// are traced here.
#if defined(BO3_TITLE) && defined(T_Cbuf_AddText)
GUEST_HOOK(T_Cbuf_AddText)
{
    static const bool traced = diag::Flag("MW2_TRACE_CBUF");
    if (traced && ctx.r4.u32) LOGI("cbuf(%u): %s", ctx.r3.u32, reinterpret_cast<const char*>(base + ctx.r4.u32));
    GUEST_ORIG(T_Cbuf_AddText)(ctx, base);
}
#endif

// The Switch 2's Switch button layout (the launcher's Button layout, its
// default): the gamepad layout the player picked in the title's options, with
// A and B, and X and Y, swapped -- in play only. The menus answer the buttons
// by their letters whatever the bindings are, so the swap is of the bindings:
// each time the title puts a layout into effect (title.h's
// T_Gamepad_ApplyConfig, at the profile's load and at each change), its own
// bind_swap exchanges the two buttons' bindings, run as the layout itself was.
// MW2_BUTTONS=letters (the launcher's Default) leaves the layout as it is.
#if defined(MW2_SWITCH2) && defined(T_Gamepad_ApplyConfig) && defined(T_Cmd_ExecuteSingleCommand)
#include <algorithm>
#include <cstdlib>
#include <ppc_config.h>
namespace
{
    // The prompts in play show the button a command is bound to, by the
    // title's table of the keys' localised names: { name, key } pairs,
    // "KEY_BUTTON_A" for key 1 (BUTTON_A), _B 2, _X 3, _Y 4 (the campaign's at
    // 82748A80). With the bindings swapped, the prompt for the jump would name
    // B, the reload Y: the buttons the player presses, by their letters. The
    // Switch layout shows them as the layout has them instead -- the jump A,
    // the reload X, the button where the Xbox's is -- by giving each pair of
    // names the other's key in that table. Only the names shown change: a
    // binding or a configuration names a key through the other table, of
    // "BUTTON_A" and the rest. Found in the image rather than written down,
    // so the three executables are one code.
    void SwapPromptNames()
    {
        uint8_t* image = static_cast<uint8_t*>(guest::Translate(uint32_t(PPC_IMAGE_BASE)));
        uint8_t* const end = image + PPC_IMAGE_SIZE;
        const char* const names[4] = { "KEY_BUTTON_A", "KEY_BUTTON_B", "KEY_BUTTON_X", "KEY_BUTTON_Y" };
        uint8_t* entries[4]{};
        for (int i = 0; i < 4; i++)
        {
            const size_t length = std::strlen(names[i]) + 1;   // with its terminator
            uint8_t* text = std::search(image, end, names[i], names[i] + length);
            if (text == end) break;
            const uint32_t at = uint32_t(PPC_IMAGE_BASE) + uint32_t(text - image);
            const uint8_t pair[8] = { uint8_t(at >> 24), uint8_t(at >> 16), uint8_t(at >> 8), uint8_t(at),
                                      0, 0, 0, uint8_t(i + 1) };
            uint8_t* entry = std::search(image, end, pair, pair + 8);
            if (entry == end) break;
            entries[i] = entry;
        }
        if (!entries[0] || !entries[1] || !entries[2] || !entries[3])
        {
            LOGW("buttons: the prompts' table of button names was not found; they name the buttons pressed");
            return;
        }
        const uint8_t key[4] = { 2, 1, 4, 3 };   // A shows for B's key, B for A's, X for Y's, Y for X's
        for (int i = 0; i < 4; i++) entries[i][7] = key[i];
        LOGI("buttons: the prompts name the Switch layout's buttons as the game's layout has them (table at %08X)",
             uint32_t(PPC_IMAGE_BASE) + uint32_t(entries[0] - image));
    }
}

GUEST_HOOK(T_Gamepad_ApplyConfig)
{
    const uint32_t controller = ctx.r3.u32, sp = ctx.r1.u32;
    GUEST_ORIG(T_Gamepad_ApplyConfig)(ctx, base);
    static const bool swapped = [] {
        const char* layout = std::getenv("MW2_BUTTONS");
        return !layout || std::strcmp(layout, "letters") != 0;
    }();
    if (!swapped || sp < 0x1000) return;
    static const bool named = (SwapPromptNames(), true);
    (void)named;
    const PPCContext saved = ctx;
    for (const char* line : { "bind_swap BUTTON_A BUTTON_B", "bind_swap BUTTON_X BUTTON_Y" })
    {
        const uint32_t scratch = (sp - 0x100) & ~0xFu;
        std::memcpy(base + scratch, line, std::strlen(line) + 1);
        ctx = saved;
        ctx.r1.u64 = (sp - 0x200) & ~0xFull;
        ctx.r3.u64 = 0;              // localClientNum
        ctx.r4.u64 = controller;
        ctx.r5.u64 = scratch;
        GUEST_FUNC(T_Cmd_ExecuteSingleCommand)(ctx, base);
    }
    ctx = saved;
    LOGI("buttons: the Switch layout: A and B, X and Y swapped in play (controller %u)", controller);
}
#endif

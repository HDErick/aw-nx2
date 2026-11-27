// The one entry the homebrew menu has for Advanced Warfare. The campaign and
// the two multiplayer builds are programs of their own in sdmc:/aw-nx/bin/,
// and a running one cannot start another (horizon::HandOver), so this one
// starts them: the player's choices go into .env, which the runtime reads at
// its start, and hbloader is told which program to load once this one
// returns. A title that asked for the other left next.txt, and the launcher
// carries on with it. The Android app's start screen and settings, on the
// libnx console.
#include "content.h"

#include <switch.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#ifndef AW_NX_VERSION
#define AW_NX_VERSION "0"
#endif

namespace
{
    constexpr const char* kEnvFile = "sdmc:/aw-nx/.env";
    constexpr const char* kNextFile = "sdmc:/aw-nx/next.txt";
    constexpr const char* kLaunchDataFile = "sdmc:/aw-nx/launchdata.bin";
    constexpr const char* kGameFolder = "sdmc:/aw-nx/game";
    constexpr const char* kDlcFolder = "sdmc:/aw-nx/dlc";
    constexpr const char* kDefaultRelay = "mw3.yassin.app:3074";
    // The launcher's own line in .env; the runtime reads only MW2_ ones.
    constexpr const char* kMultiplayerKey = "AWNX_MULTIPLAYER";
    constexpr int kWidth = 80;
    constexpr u64 kContinueSeconds = 3;

    enum class Program { Campaign, Multiplayer, Updated };

    const char* PathOf(Program program)
    {
        switch (program)
        {
        case Program::Campaign: return "sdmc:/aw-nx/bin/aw.nro";
        case Program::Multiplayer: return "sdmc:/aw-nx/bin/awmp.nro";
        case Program::Updated: return "sdmc:/aw-nx/bin/awmp17.nro";
        }
        return "";
    }

    bool IsFile(const char* path)
    {
        struct stat st{};
        return stat(path, &st) == 0 && S_ISREG(st.st_mode);
    }

    // Exo Zombies is the updated multiplayer started in its zombies mode: the
    // launch data the campaign's menu would leave, 0x3F8 bytes, the first
    // word 11 and the mode, 5, at 0x3D8 (Dlc.kt's zombiesLaunchData).
    std::vector<uint8_t> ZombiesLaunchData()
    {
        std::vector<uint8_t> data(0x3F8, 0);
        data[3] = 0x0B;
        data[0x3D8 + 3] = 0x05;
        return data;
    }

    // .env: one NAME=value a line. Lines the launcher does not manage stay as
    // they are, in their order; an empty value is no line at all, which is
    // how the runtime reads one (env::Text).
    struct Env
    {
        std::vector<std::string> lines;

        void Load()
        {
            lines.clear();
            FILE* file = std::fopen(kEnvFile, "r");
            if (!file) return;
            char buffer[1024];
            while (std::fgets(buffer, sizeof buffer, file))
            {
                std::string line = buffer;
                while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
                lines.push_back(line);
            }
            std::fclose(file);
        }

        int Find(const char* key) const
        {
            const size_t length = std::strlen(key);
            for (size_t i = 0; i < lines.size(); i++)
                if (lines[i].size() > length && lines[i].compare(0, length, key) == 0 && lines[i][length] == '=')
                    return int(i);
            return -1;
        }

        bool Has(const char* key) const { return Find(key) >= 0; }

        std::string Get(const char* key, const std::string& fallback) const
        {
            const int at = Find(key);
            return at < 0 ? fallback : lines[size_t(at)].substr(std::strlen(key) + 1);
        }

        void Set(const char* key, const std::string& value)
        {
            const int at = Find(key);
            if (value.empty())
            {
                if (at >= 0) lines.erase(lines.begin() + at);
                return;
            }
            const std::string line = std::string(key) + "=" + value;
            if (at >= 0) lines[size_t(at)] = line;
            else lines.push_back(line);
        }

        bool Save() const
        {
            mkdir("sdmc:/aw-nx", 0777);
            FILE* file = std::fopen(kEnvFile, "w");
            if (!file) return false;
            for (const std::string& line : lines) std::fprintf(file, "%s\n", line.c_str());
            return std::fclose(file) == 0;
        }
    };

    struct Choice
    {
        std::string value, label;
    };

    struct Setting
    {
        const char* key;
        const char* label;
        const char* help;
        std::vector<Choice> choices;    // none: text, from the keyboard
        std::string fallback;           // its value while .env has no line
        int longest = 0;
        bool secret = false;
    };

    // Printable ASCII, as a gamertag is; at most `longest` characters.
    std::string Plain(const std::string& text, size_t longest)
    {
        std::string out;
        for (const char c : text)
            if (c >= 0x20 && c < 0x7F && out.size() < longest) out += c;
        while (!out.empty() && out.back() == ' ') out.pop_back();
        while (!out.empty() && out.front() == ' ') out.erase(out.begin());
        return out;
    }

    // The name the Android app would take from the device: the console's
    // user who started the game, else the console's own nickname.
    std::string Nickname()
    {
        std::string name;
        if (R_SUCCEEDED(accountInitialize(AccountServiceType_Application)))
        {
            AccountUid user{};
            if (R_FAILED(accountGetPreselectedUser(&user)) || !accountUidIsValid(&user))
                accountGetLastOpenedUser(&user);
            AccountProfile profile;
            if (accountUidIsValid(&user) && R_SUCCEEDED(accountGetProfile(&profile, user)))
            {
                AccountProfileBase base{};
                if (R_SUCCEEDED(accountProfileGet(&profile, nullptr, &base))) name = Plain(base.nickname, 15);
                accountProfileClose(&profile);
            }
            accountExit();
        }
        if (name.empty() && R_SUCCEEDED(setsysInitialize()))
        {
            SetSysDeviceNickName nickname{};
            if (R_SUCCEEDED(setsysGetDeviceNickname(&nickname))) name = Plain(nickname.nickname, 15);
            setsysExit();
        }
        return name.empty() ? "Player" : name;
    }

    bool Keyboard(const char* title, const std::string& initial, int longest, std::string& out)
    {
        SwkbdConfig keyboard;
        if (R_FAILED(swkbdCreate(&keyboard, 0))) return false;
        swkbdConfigMakePresetDefault(&keyboard);
        swkbdConfigSetHeaderText(&keyboard, title);
        swkbdConfigSetGuideText(&keyboard, title);
        swkbdConfigSetInitialText(&keyboard, initial.c_str());
        swkbdConfigSetStringLenMax(&keyboard, u32(longest));
        char text[256] = {};
        const Result rc = swkbdShow(&keyboard, text, sizeof text);
        swkbdClose(&keyboard);
        if (R_FAILED(rc)) return false;
        out = text;
        return true;
    }

    // ---- the screen: libnx's console, 80 columns by 45 rows ------------------
    constexpr const char* kTitle = "\x1b[1;37m";
    constexpr const char* kAccent = "\x1b[1;36m";
    constexpr const char* kNormal = "\x1b[0;37m";
    constexpr const char* kDim = "\x1b[2;37m";
    constexpr const char* kGood = "\x1b[1;32m";
    constexpr const char* kBad = "\x1b[1;31m";
    constexpr const char* kWarn = "\x1b[1;33m";
    constexpr const char* kSelected = "\x1b[0;30;47m";

    void Print(int row, int column, const char* style, const std::string& text)
    {
        std::printf("\x1b[%d;%dH%s%s\x1b[0m", row, column, style, text.c_str());
    }

    // `text` wrapped at `width` from `column`; the rows it took.
    int Wrapped(int row, int column, int width, const char* style, const std::string& text)
    {
        int used = 0;
        size_t at = 0;
        while (at < text.size())
        {
            size_t end = std::min(text.size(), at + size_t(width));
            if (end < text.size())
            {
                const size_t space = text.rfind(' ', end);
                if (space != std::string::npos && space > at) end = space;
            }
            Print(row + used++, column, style, text.substr(at, end - at));
            at = end;
            while (at < text.size() && text[at] == ' ') at++;
        }
        return used;
    }

    class Launcher
    {
    public:
        void Load()
        {
            env.Load();
            found = content::Scan(kGameFolder, kDlcFolder);
            nickname = Nickname();
            MakeSettings();
            FILE* file = std::fopen(kNextFile, "r");
            if (file)
            {
                char line[64] = {};
                if (std::fgets(line, sizeof line, file))
                {
                    std::string xex = line;
                    while (!xex.empty() && (xex.back() == '\n' || xex.back() == '\r')) xex.pop_back();
                    if (xex == "default.xex") { pending = Program::Campaign; continuing = true; }
                    else if (xex == "default_mp.xex") { pending = MultiplayerProgram(); continuing = true; }
                }
                std::fclose(file);
                if (continuing) deadline = armGetSystemTick() + armNsToTicks(kContinueSeconds * 1000000000ull);
                else std::remove(kNextFile);
            }
            dirty = true;
        }

        // One frame of input; true once the launcher is to return, with or
        // without a program for hbloader to load.
        bool Step(u64 down)
        {
            if (continuing) StepContinue(down);
            else if (settingsOpen) StepSettings(down);
            else StepHome(down);
            if (dirty)
            {
                dirty = false;
                std::printf("\x1b[2J");
                if (continuing) DrawContinue();
                else if (settingsOpen) DrawSettings();
                else DrawHome();
            }
            return leaving;
        }

    private:
        enum class Action { Campaign, Multiplayer, Zombies, Bots, Settings, Quit };
        struct Entry
        {
            Action action;
            std::string label, value, detail;
        };

        Env env;
        content::Found found;
        std::string nickname;
        std::vector<Setting> settings;
        size_t home = 0, setting = 0;
        bool settingsOpen = false;
        bool continuing = false;
        Program pending = Program::Campaign;
        u64 deadline = 0, shownSeconds = ~0ull;
        std::string status;
        const char* statusStyle = kWarn;
        bool dirty = true;
        bool leaving = false;

        void MakeSettings()
        {
            std::vector<Choice> bots{ { "0", "None" } };
            for (int n = 1; n <= 11; n++) bots.push_back({ std::to_string(n), std::to_string(n) });
            settings = {
                { "MW2_NAME", "Player name",
                  "The name other players see, and your profile's. Up to 15 letters; the console's user name until "
                  "you change it.",
                  {}, nickname, 15 },
                { "MW2_NETWORK", "Play with",
                  "Online and LAN both show other players' games in the game's System Link menu: host one there, or "
                  "join one from its list. Online plays with everyone on the relay server, the Android and PC ports' "
                  "players too.",
                  { { "server", "Online: everyone on the relay server" },
                    { "lan", "LAN: this network only" },
                    { "none", "Off: no network" } },
                  "server" },
                { "MW2_SERVER", "Relay server",
                  "The server Online plays through: host or host:port (port 3074 when none is given). No password "
                  "is needed for mw3.yassin.app.",
                  {}, kDefaultRelay, 63 },
                { "MW2_SERVER_PASSWORD", "Relay password", "Only for a relay server that asks for one.",
                  {}, "", 63, true },
                { "MW2_LIVE", "Xbox LIVE sign-in",
                  "Signed in, multiplayer's Xbox LIVE menu finds playlists and other players' games on the relay. "
                  "Automatic signs in when playing Online.",
                  { { "", "Automatic" }, { "1", "Always" }, { "0", "Never" } }, "" },
                { "MW2_LAN_ACCEPT", "Accept invitations",
                  "A host's invitation to his lobby joins it without asking first.",
                  { { "", "Ask" }, { "1", "Join at once" } }, "" },
                { "MW2_UNLOCK_ALL", "Unlock everything",
                  "Multiplayer's weapons, attachments, exo abilities and the rest unlocked from the start.",
                  { { "1", "On" }, { "0", "Off" } }, "1" },
                { "MW2_BOTS", "Bots",
                  "Computer players for the matches this console hosts: System Link, Create Game, or a private "
                  "match. They do nothing in a match somebody else hosts.",
                  bots, "0" },
                { "MW2_BOT_SKILL", "Bot difficulty", "How well the bots play.",
                  { { "0", "Recruit" }, { "1", "Regular" }, { "2", "Hardened" }, { "3", "Veteran" } }, "1" },
                { "MW2_BOT_TEAMS", "Bot teams", "Where the bots play in a team game.",
                  { { "", "On both teams" }, { "against", "All bots against the players" } }, "" },
                { kMultiplayerKey, "Multiplayer version",
                  "Title update 17 plays the map packs and Exo Zombies, and needs the update and all six "
                  "Compatibility Packs in sdmc:/aw-nx/dlc. Players on the other version cannot join your games.",
                  { { "auto", "Automatic" }, { "update", "Title update 17" }, { "disc", "The disc's" } }, "auto" },
                { "MW2_FPS_LIMIT", "Frame rate limit",
                  "30 is steadier where a level is too much for the console at 60.",
                  { { "60", "60 frames a second" }, { "30", "30 frames a second" } }, "60" },
                { "MW2_ADAPTIVE", "Graphics",
                  "Adaptive draws the scene a little smaller and leaves shadows out while the console is behind, "
                  "and distant models simpler, nearer 60 frames a second. Full quality keeps every pixel, shadow "
                  "and mesh, at 40 to 45 in a match.",
                  { { "", "Adaptive" }, { "0", "Full quality" } }, "" },
                { "MW2_CLOCKS", "Clocks",
                  "With Horizon-OC (V2, Lite, OLED) the game asks for 1963 MHz of CPU and 1075 of GPU, about a "
                  "tenth more frames; keep its RAM overclock off, which crashed the game. Stock stays at 1785 and "
                  "921 MHz and lasts longer on battery.",
                  { { "", "Overclocked where installed" }, { "stock", "Stock" } }, "" },
            };
        }

        Setting* Find(const char* key)
        {
            for (Setting& s : settings)
                if (std::strcmp(s.key, key) == 0) return &s;
            return nullptr;
        }

        std::string Value(const Setting& s) const { return env.Get(s.key, s.fallback); }

        std::string Shown(const Setting& s) const
        {
            const std::string value = Value(s);
            if (s.choices.empty()) return s.secret ? (value.empty() ? "(none)" : "********") : value;
            for (const Choice& c : s.choices)
                if (c.value == value) return c.label;
            return value;
        }

        void Change(Setting& s, int step)
        {
            if (s.choices.empty())
            {
                std::string text;
                if (!Keyboard(s.label, Value(s), s.longest, text)) return;
                text = Plain(text, size_t(s.longest));
                if (std::strcmp(s.key, "MW2_NAME") == 0 && text.empty()) return;
                if (std::strcmp(s.key, "MW2_SERVER") == 0 && text.empty()) text = kDefaultRelay;
                env.Set(s.key, text);
            }
            else
            {
                const std::string value = Value(s);
                int at = 0;
                for (size_t i = 0; i < s.choices.size(); i++)
                    if (s.choices[i].value == value) at = int(i);
                const int count = int(s.choices.size());
                at = ((at + step) % count + count) % count;
                const std::string& chosen = s.choices[size_t(at)].value;
                // The fallback is what no line means; for a choice with a
                // value of its own the line is written all the same.
                if (chosen.empty()) env.Set(s.key, "");
                else env.Set(s.key, chosen);
            }
            if (!env.Save()) Say(kBad, "sdmc:/aw-nx/.env could not be written.");
            dirty = true;
        }

        Program MultiplayerProgram() const
        {
            const std::string mode = env.Get(kMultiplayerKey, "auto");
            if (mode == "disc") return Program::Multiplayer;
            if (mode == "update") return Program::Updated;
            return found.UpdateReady() && IsFile(PathOf(Program::Updated)) ? Program::Updated : Program::Multiplayer;
        }

        void Say(const char* style, const std::string& text)
        {
            status = text;
            statusStyle = style;
            dirty = true;
        }

        // Every MW2_ setting a line in .env, the Android app's defaults where
        // the player chose nothing, then hbloader is told what to load.
        bool Start(Program program, const std::vector<uint8_t>* launchData)
        {
            const char* path = PathOf(program);
            const bool campaign = program == Program::Campaign;
            if (campaign ? !found.campaign : !found.multiplayer)
            {
                Say(kBad, std::string(kGameFolder) + (campaign ? "/default.xex" : "/default_mp.xex") +
                              " is missing: copy the disc's files to " + kGameFolder + ".");
                return false;
            }
            if (!IsFile(path))
            {
                Say(kBad, std::string(path) + " is missing.");
                return false;
            }
            if (!envHasNextLoad())
            {
                Say(kBad, "This loader cannot start another program; start it from the Homebrew Menu.");
                return false;
            }
            for (const Setting& s : settings)
                if (std::strncmp(s.key, "MW2_", 4) == 0 && !s.fallback.empty() && !env.Has(s.key))
                    env.Set(s.key, s.fallback);
            env.Save();
            if (launchData)
            {
                if (FILE* file = std::fopen(kLaunchDataFile, "wb"))
                {
                    std::fwrite(launchData->data(), 1, launchData->size(), file);
                    std::fclose(file);
                }
            }
            else if (!continuing) std::remove(kLaunchDataFile);
            std::remove(kNextFile);
            char argv[300];
            std::snprintf(argv, sizeof argv, "\"%s\"", path);
            if (R_FAILED(envSetNextLoad(path, argv)))
            {
                Say(kBad, "hbloader would not take the next program.");
                return false;
            }
            leaving = true;
            return true;
        }

        std::vector<Entry> Entries() const
        {
            std::vector<Entry> entries;
            entries.push_back({ Action::Campaign, "CAMPAIGN", found.campaign ? "" : "MISSING",
                                "The story. Your progress and settings are kept in sdmc:/aw-nx." });
            const Program mp = MultiplayerProgram();
            entries.push_back({ Action::Multiplayer, "MULTIPLAYER",
                                !found.multiplayer ? "MISSING"
                                : mp == Program::Updated ? "TITLE UPDATE 17" : "DISC",
                                mp == Program::Updated
                                    ? "Multiplayer with title update 17: the map packs, on the relay, on the local "
                                      "network, or with bots. Exo Survival is in its menu."
                                    : "Multiplayer as on the disc: on the relay, on the local network, or with bots. "
                                      "Exo Survival is in its menu. Map packs need title update 17 and all six "
                                      "Compatibility Packs." });
            if (mp == Program::Updated)
                entries.push_back({ Action::Zombies, "EXO ZOMBIES", "",
                                    "Exo Zombies, from your own map packs: the multiplayer with the title update, "
                                    "started in its zombies mode. Xbox LIVE or System Link, as in multiplayer." });
            const int bots = std::atoi(env.Get("MW2_BOTS", "0").c_str());
            std::string skill = "Regular";
            for (const Setting& s : settings)
                if (std::strcmp(s.key, "MW2_BOT_SKILL") == 0) skill = Shown(s);
            entries.push_back({ Action::Bots, "BOTS",
                                bots ? std::to_string(bots) + " - " + skill : "OFF",
                                "Left and right: how many computer players join the matches this console hosts "
                                "(System Link, Create Game, a private match). Difficulty and teams are in Settings." });
            entries.push_back({ Action::Settings, "SETTINGS", "",
                                "Your name, the network and relay server, unlocks, bots, the frame rate, graphics "
                                "and clocks." });
            entries.push_back({ Action::Quit, "QUIT", "", "Back to the Homebrew Menu." });
            return entries;
        }

        void StepHome(u64 down)
        {
            const std::vector<Entry> entries = Entries();
            if (home >= entries.size()) home = entries.size() - 1;
            if (down & HidNpadButton_AnyUp) { home = (home + entries.size() - 1) % entries.size(); dirty = true; }
            if (down & HidNpadButton_AnyDown) { home = (home + 1) % entries.size(); dirty = true; }
            const Action action = entries[home].action;
            if (action == Action::Bots && (down & (HidNpadButton_AnyLeft | HidNpadButton_AnyRight)))
                if (Setting* bots = Find("MW2_BOTS")) Change(*bots, (down & HidNpadButton_AnyLeft) ? -1 : 1);
            if (down & HidNpadButton_Plus) leaving = true;
            if (!(down & HidNpadButton_A)) return;
            static const std::vector<uint8_t> zombies = ZombiesLaunchData();
            switch (action)
            {
            case Action::Campaign: Start(Program::Campaign, nullptr); break;
            case Action::Multiplayer: Start(MultiplayerProgram(), nullptr); break;
            case Action::Zombies: Start(Program::Updated, &zombies); break;
            case Action::Bots:
                if (Setting* bots = Find("MW2_BOTS")) Change(*bots, 1);
                break;
            case Action::Settings: settingsOpen = true; setting = 0; status.clear(); dirty = true; break;
            case Action::Quit: leaving = true; break;
            }
        }

        void StepSettings(u64 down)
        {
            if (down & HidNpadButton_AnyUp) { setting = (setting + settings.size() - 1) % settings.size(); dirty = true; }
            if (down & HidNpadButton_AnyDown) { setting = (setting + 1) % settings.size(); dirty = true; }
            Setting& s = settings[setting];
            if (down & HidNpadButton_A) Change(s, 1);
            else if (!s.choices.empty() && (down & HidNpadButton_AnyRight)) Change(s, 1);
            else if (!s.choices.empty() && (down & HidNpadButton_AnyLeft)) Change(s, -1);
            if (down & (HidNpadButton_B | HidNpadButton_Plus)) { settingsOpen = false; dirty = true; }
        }

        void StepContinue(u64 down)
        {
            const u64 now = armGetSystemTick();
            const u64 left = now >= deadline ? 0 : armTicksToNs(deadline - now) / 1000000000ull + 1;
            if (left != shownSeconds) { shownSeconds = left; dirty = true; }
            if (down & HidNpadButton_B)
            {
                continuing = false;
                std::remove(kNextFile);
                std::remove(kLaunchDataFile);
                Say(kNormal, "Stayed in the launcher.");
                return;
            }
            if ((down & HidNpadButton_A) || left == 0)
                if (!Start(pending, nullptr)) continuing = false;
        }

        void DrawHeader(const char* where)
        {
            Print(2, 3, kTitle, "CALL OF DUTY: ADVANCED WARFARE");
            Print(2, kWidth - 2 - int(std::strlen(where)), kAccent, where);
            Print(3, 3, kDim, "Nintendo Switch port  -  aw-nx " AW_NX_VERSION);
            Print(4, 3, kDim, std::string(kWidth - 5, '-'));
        }

        void DrawFooter(const char* controls)
        {
            if (!status.empty()) Wrapped(40, 3, kWidth - 6, statusStyle, status);
            Print(43, 3, kDim, std::string(kWidth - 5, '-'));
            Print(44, 3, kAccent, controls);
        }

        void DrawHome()
        {
            DrawHeader("START");
            const std::vector<Entry> entries = Entries();
            int row = 6;
            for (size_t i = 0; i < entries.size(); i++, row += 2)
            {
                const Entry& e = entries[i];
                std::string line = (i == home ? "  > " : "    ") + e.label;
                if (!e.value.empty())
                {
                    line.resize(40, ' ');
                    line += e.value;
                }
                line.resize(kWidth - 6, ' ');
                Print(row, 3, i == home ? kSelected : (e.value == "MISSING" ? kBad : kNormal), line);
            }
            Wrapped(row + 1, 5, kWidth - 10, kNormal, entries[home].detail);

            int at = 27;
            Print(at, 3, kAccent, "WHAT IS HERE");
            at += 2;
            auto item = [&](const char* name, const char* style, const std::string& text) {
                Print(at, 5, kDim, name);
                at += Wrapped(at, 22, kWidth - 25, style, text);
            };
            item("Game files", found.campaign && found.multiplayer ? kGood : kBad,
                 std::string("campaign ") + (found.campaign ? "yes" : "MISSING") + ", multiplayer " +
                     (found.multiplayer ? "yes" : "MISSING") + "  (sdmc:/aw-nx/game)");
            std::string packs;
            for (const content::MapPack& p : found.mapPacks)
                packs += (packs.empty() ? "" : ", ") + (p.name.empty() ? "Map Pack " + std::to_string(p.number) : p.name);
            item("Map packs", found.mapPacks.empty() ? kDim : kGood, packs.empty() ? "none in sdmc:/aw-nx/dlc" : packs);
            std::string compat;
            for (int n = 1; n <= 6; n++)
                if (!found.compatibility[n]) compat += (compat.empty() ? "missing: " : ", ") + std::to_string(n);
            item("Compatibility", found.MissingCompatibilityPacks() == 0 ? kGood : kWarn,
                 compat.empty() ? "all six" : compat);
            item("Title update", found.titleUpdate.empty() ? kWarn : kGood,
                 found.titleUpdate.empty() ? "none" : found.titleUpdate);
            const std::string network = env.Get("MW2_NETWORK", "server");
            const std::string name = env.Get("MW2_NAME", nickname);
            item("Network", kNormal,
                 network == "server" ? "Online on " + env.Get("MW2_SERVER", kDefaultRelay) + " as " + name
                 : network == "lan"  ? "LAN, as " + name
                                     : "off");
            DrawFooter("A Start    Up/Down Choose    Left/Right Bots    + Quit");
        }

        void DrawSettings()
        {
            DrawHeader("SETTINGS");
            int row = 6;
            for (size_t i = 0; i < settings.size(); i++, row += 2)
            {
                const Setting& s = settings[i];
                std::string line = (i == setting ? "  > " : "    ") + std::string(s.label);
                line.resize(30, ' ');
                line += Shown(s);
                line.resize(kWidth - 6, ' ');
                Print(row, 3, i == setting ? kSelected : kNormal, line);
            }
            Wrapped(row + 1, 5, kWidth - 10, kNormal, settings[setting].help);
            Wrapped(row + 5, 5, kWidth - 10, kDim, "Saved in sdmc:/aw-nx/.env; the game reads them when it starts.");
            DrawFooter(settings[setting].choices.empty() ? "A Type    Up/Down Choose    B Back"
                                                         : "A/Right Next    Left Previous    Up/Down Choose    B Back");
        }

        void DrawContinue()
        {
            DrawHeader("");
            const bool campaign = pending == Program::Campaign;
            Print(14, 5, kTitle, campaign ? "CARRYING ON IN THE CAMPAIGN" : "CARRYING ON IN MULTIPLAYER");
            Wrapped(16, 5, kWidth - 10, kNormal,
                    std::string("The game closed to start ") + (campaign ? "the campaign" : "multiplayer") +
                        ". It starts in " + std::to_string(shownSeconds) + ".");
            DrawFooter("A Start now    B Stay in the launcher");
        }
    };
}

int main(int, char**)
{
    consoleInit(nullptr);
    // Any controller: a pad's player number is wherever the system put it.
    padConfigureInput(8, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeAny(&pad);

    Launcher launcher;
    launcher.Load();
    while (appletMainLoop())
    {
        padUpdate(&pad);
        if (launcher.Step(padGetButtonsDown(&pad))) break;
        consoleUpdate(nullptr);
    }
    consoleExit(nullptr);
    return 0;
}

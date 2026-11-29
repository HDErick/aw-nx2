"""The scenarios of the Switch loop (tools/switch/loop.sh): what a run is asked to do.

One description drives all three layers (the Windows build, the emulator and
the console): a scenario is a program, a console script (`MW2_CONSOLE`) and a
pad script (`MW2_INPUT_SCRIPT`) on the game's own clock, and a length
(`MW2_RUN_SECONDS`), so nothing has to press a button from outside and a run
is the same run every time. The times are the console's, which loads slowest;
a faster machine reaches each screen earlier and waits there.
"""
from dataclasses import dataclass, field
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "visualqa"))
from scenarios import walk  # noqa: E402  (tools/visualqa/scenarios.py)


def zombies_launch_data():
    """The launch data Exo Zombies is started with (switch/launcher/main.cpp, ZombiesLaunchData)."""
    data = bytearray(0x3F8)
    data[3] = 0x0B
    data[0x3D8 + 3] = 0x05
    return bytes(data)


@dataclass
class Scenario:
    name: str
    program: str              # aw, awmp or awmp17: the NRO, and the Windows build of the same title
    executable: str           # default.xex or default_mp.xex, in the game folder
    seconds: int              # MW2_RUN_SECONDS on the console, from the program's start
    console: str              # MW2_CONSOLE, on the title's own clock (it starts when the title's console does)
    inputs: str               # MW2_INPUT_SCRIPT up to play, on the pad's clock (it starts at the first poll)
    play_from: float          # the walk starts here on the pad's clock
    what: str
    reached: str = ""         # a pattern the log has once the level or match is loaded: without it the run measured a menu
    combat_from: float = None
    options: dict = field(default_factory=dict)
    launch_data: bytes = None
    # Seconds the same run needs on a machine that loads faster: (seconds, play_from).
    fast: tuple = None
    # The pad script up to play there, where the menus come at other times than on the console.
    fast_inputs: str = None
    # The last so many seconds of the run are what is measured: the title's clocks start at
    # other times on each machine (the console boots the campaign for two minutes), the end is
    # the same on all, and by then the walk is under way.
    measure: int = 60
    # Or, for a mode that ends by itself, (from, to) in seconds after the level is in play.
    after_play: tuple = None

    def timing(self, layer):
        if layer != "hw" and self.fast:
            return self.fast
        return self.seconds, self.play_from

    def window(self, layer):
        seconds, _ = self.timing(layer)
        return seconds - 2 - self.measure, seconds - 2

    def switches(self, layer):
        seconds, play_from = self.timing(layer)
        steps = walk(play_from, seconds - 2, self.combat_from)
        inputs = self.fast_inputs if layer != "hw" and self.fast_inputs else self.inputs
        values = {
            "MW2_LOG_TIME": "1", "MW2_REPORT": "1", "MW2_REPORT_SECONDS": "1", "MW2_STUTTERS": "1",
            "MW2_RUN_SECONDS": str(seconds), "MW2_CONSOLE": self.console,
            "MW2_INPUT_SCRIPT": f"{inputs},{steps}" if inputs else steps,
            "MW2_UNLOCK_ALL": "1", "MW2_FPS_LIMIT": "60",
        }
        values.update(self.options)
        return values


# Start through the title screen and a first run's screens, then A now and then: a card
# without a save device asks before the level goes on (A jumps once it has).
_TO_LEVEL = "8:start,11:start,14:start,17:start,20:start,24:start,28:start," + ",".join(
    f"{at}:a" for at in range(60, 105, 6))
# A private match through the menus on a PC or a phone (tools/visualqa's aw-match): the second
# entry twice, the map from ui_mapname at 45 s, then A through the team and class menus.
_PC_MATCH = "20:down:0.07,22:down:0.07,24:a,38:down:0.07,40:a,54:a,100:a,106:a,112:a"

SCENARIOS = [
    # On the console the title's console is up 129 s after the start and Seoul in play 88 s
    # after that (29 November 2026).
    Scenario("campaign", "aw", "default.xex", 310,
             "40:set ui_autoContinue 1;42:devmap seoul;100:god", _TO_LEVEL, 110,
             "Campaign, Induction (Seoul): the drop and the street", reached=r"level: seoul", combat_from=110,
             options={"MW2_NO_CHECKPOINT_WRITE": "1", "MW2_NETWORK": "none"}, fast=(180, 110)),
    # Title update 17's System Link match, through its menus as a player goes (the console's
    # measured run of 28 November): Sideshow, six bots from MW2_BOTS, a walk from the spawn.
    Scenario("tdm", "awmp17", "default_mp.xex", 215,
             "45:set ui_mapname mp_clowntown3;50:set ui_mapname mp_clowntown3",
             "3:down,4:down,5:a,12:down,13:a,32:a," + ",".join(f"{at}:a:0.2" for at in range(80, 111, 3)), 150,
             "Team Deathmatch on Sideshow (title update 17) with six bots", reached=r"level: mp_clowntown3",
             combat_from=150, options={"MW2_BOTS": "6", "MW2_NET_LINK": "1"}, fast=(200, 125), fast_inputs=_PC_MATCH),
    Scenario("zombies", "awmp17", "default_mp.xex", 215,
             "45:set ui_mapname mp_zombie_lab;50:set ui_mapname mp_zombie_lab",
             "3:down,4:down,5:a,12:down,13:a,32:a," + ",".join(f"{at}:a:0.2" for at in range(80, 111, 3)), 150,
             "Exo Zombies, Outbreak: round 1", reached=r"level: mp_zombie_lab", combat_from=150,
             options={"MW2_NET_LINK": "1"}, launch_data=zombies_launch_data(), fast=(200, 125),
             fast_inputs=_PC_MATCH, after_play=(5, 40)),
]


def named(name):
    for scenario in SCENARIOS:
        if scenario.name == name:
            return scenario
    raise SystemExit(f"no scenario {name}: one of {', '.join(s.name for s in SCENARIOS)}")

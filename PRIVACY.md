# Privacy

aw-nx has no accounts, no adverts, no analytics and no update check. The
launcher itself never goes on the network. The game does for one thing:

| What | When | What leaves the Switch |
|---|---|---|
| Online play | When **Settings, Play with** is Online (the default) and you play multiplayer or Exo Zombies | Game traffic through the relay server you chose (the project's is `mw3.yassin.app`), as with any game server: it sees your IP address while you are connected and logs it with the time you joined and left, and your player name is seen by the other players. Other players see the relay's address, never yours. |

With **Play with: LAN** the game talks only to consoles and devices on your
own network; with **Off**, to nothing.

Your game files, saves, settings, logs and `report.txt` never leave the
Switch: a report goes somewhere only when you copy it off the SD card and send
it yourself. The QR codes on the **Report a problem** screen are only links
(the issues page and the Discord) for your phone to open.

The online builder ([aw-nx-builder](https://github.com/yassinsolim/aw-nx-builder))
runs in your own private GitHub repository: the files you upload and the
programs it builds stay there, as a draft release only you can see.

The Android port's privacy notes, which cover its update check and optional
performance reports, are in [aw-recomp's PRIVACY.md](https://github.com/yassinsolim/aw-recomp/blob/main/PRIVACY.md).

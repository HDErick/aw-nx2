# aw-nx

Call of Duty: Advanced Warfare (Xbox 360) on a modded Nintendo Switch, built
on the static recompilation from [aw-recomp](https://github.com/yassinsolim/aw-recomp)
(the Android port) with a Horizon/libnx platform layer. The Switch-specific
pieces (sparse guest memory window, NVK on Tegra X1, audout, sockets, NSP
packaging) follow the approach proven by [mw2nx](https://github.com/kyokoxdev/mw2nx).

**No game data is included or ever committed.** You need your own copies of the
AW Game Disc and Install Disc (USA/EUR 2014, no title update).

## Status

Early bring-up. See `docs/` as it grows.

| Area | State |
| --- | --- |
| Toolchain (devkitA64 GCC 15, libnx) in WSL | done |
| Switch dev loop (nxdev file server, auto-recovery, screenshots) | done |
| Video capture (SysDVR) | installed, RTSP unreliable on static screens |
| Recompiled AW code building for aarch64 Horizon | in progress |
| Renderer (Vulkan via NVK) | pending |
| Audio / input / network | pending |

## Dev loop tools (`switch/dev/`)

| Tool | What it does |
| --- | --- |
| `nxdev/` | Switch NRO: disables sleep, prints system info, serves a TCP command protocol on port 5555 (LIST/GET/PUT/DEL/MKDIR/MOVE/LAUNCH/REBOOT). Shows an uptime/frame heartbeat in the corner so a hung app is obvious in screenshots. |
| `nxdev.py` | PC client: `info`, `ls`, `put`, `puttree`, `get`, `cat`, `rm`, `mkdir`, `mv`, `launch`, `reboot`. |
| `bot.py` | sys-botbase client (TCP 6000): screenshots (`shot`), button clicks/holds. |
| `recover.py` | Hands-free recovery: reaches the HOME menu (screenshot-verified), closes the running title, starts hbmenu via title takeover (hold R), pushes nxdev with nxlink, and waits for it. Every confirming button press is gated on a screenshot match. |

Host defaults to `192.168.1.242`; override with `NX_HOST`.

### Console setup used for development

- Atmosphère 1.10.2 on emuMMC, firmware 20.4.0, Switch OLED.
- hekate `autoboot` set to the emuMMC entry so remote reboots come back without input.
- Atmosphère `fatal_auto_reboot_interval` set so crashes reboot automatically.
- sys-botbase (remote input + screenshots), SysDVR + dvr-patches (capture).
- Sleep disabled by nxdev at startup.

## Building

Requires devkitPro (devkitA64 + libnx). In WSL:

```sh
source /etc/profile.d/devkitpro.sh
make -C switch/dev/nxdev
```

## License

GPL-3.0, matching aw-recomp and mw2nx.

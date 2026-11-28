# aw-nx-builder: build aw-nx without a PC

A template for players of [aw-nx](https://github.com/yassinsolim/aw-nx), Call of
Duty: Advanced Warfare on a modded Nintendo Switch, who have no PC that can
build it. GitHub builds it for you, in a **private** repository of your own,
from the executables of **your own disc**. You need the Switch, a phone (or
any browser), a free GitHub account, and a way to copy files to and from the
SD card: a card reader, or [ftpd](https://github.com/mtheall/ftpd) on the
Switch with an FTP app on the phone.

## Steps

1. **The launcher.** From [aw-nx's releases](https://github.com/yassinsolim/aw-nx/releases/latest),
   download `aw-nx.nro` and copy it to `switch/aw-nx/aw-nx.nro` on the SD card.
2. **Your game.** Copy your disc images (`.iso`) into the SD card's `aw-nx`
   folder. If you have the title update and map packs (the folders under
   `Content/0000000000000000/41560914` on the Xbox 360's drive), copy those
   files into `aw-nx/dlc`. An `.iso` is larger than 4 GB, so the card must be
   exFAT for it.
3. **On the Switch**, hold **R** while starting any game, and choose Call of
   Duty: Advanced Warfare in the Homebrew Menu. In **Help and tools**:
   - **Install from disc images**: unpacks the game's files (the `.iso` files
     can be deleted afterwards).
   - **Files for the online builder**: writes `aw-default.xex`,
     `aw-default_mp.xex` and (with the title update) `aw-default_mp.xexp` into
     `aw-nx/upload`. Copy the three to your phone.
4. **Here**: **Use this template**, **Create a new repository**, and choose
   **Private**.
5. In your new repository: **Add file**, **Upload files**, pick the files,
   **Commit changes**. The build starts by itself (**Actions** shows it) and
   takes an hour or two.
6. When it is done: **Releases**, the draft **My aw-nx ... programs**, download
   `aw-nx-sd.zip`. Unzip it and copy what is inside (the folders `aw-nx` and
   `switch`) to the root of the SD card, over what is there.
7. Start the launcher again (hold **R** while starting a game). Play.

When a new aw-nx version comes out: **Actions**, **Build my Switch programs**,
**Run workflow**, and copy the new `aw-nx-sd.zip` over the old as in step 6.

## Keep it private

The executables and the programs contain the game's code. They are yours
alone: **never make your copy of this repository public, and never share the
programs.** The workflow refuses to run in a public repository, and keeps the
programs as a draft release that only you can see. This template itself
contains nothing of any game.

The workflow is one file,
[.github/workflows/build-switch-programs.yml](.github/workflows/build-switch-programs.yml);
its source is kept in aw-nx under `switch/builder/`. The build is aw-nx's
`switch/setup.sh`, the same script a Linux PC runs.

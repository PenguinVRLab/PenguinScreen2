# PenguinScreen2

Play your PS2 library in VR - a head-tracked virtual screen for every game, with real
geometric 3D depth and head-driven cameras on profiled titles, streamed to a headset from your own PC or Steam Deck.

**Which games get what:** [`GAMES.md`](GAMES.md) lists every game with a VR profile in this release (head tracking,
stereoscopic 3D, and more), and where each game stands.

PenguinScreen2 is **built on [PCSX2](https://pcsx2.net)**, the long-running
open-source PlayStation 2 emulator. The emulation is PCSX2's work and lineage;
PenguinScreen2 adds the VR presentation layer, per-game 3D tuning, and the
profile system. The emulator - VR code included - is free software
(**GPL-3.0-or-later** - see `COPYING.GPLv3`); the bundled launch VR profiles
are the author's own work, provided under a separate non-commercial license
(see `bin/resources/vr-profiles/LICENSE.md`).

## The four views: how far each game goes in VR

A PS2 game was made for a TV. It draws a fixed slice of its world, 20 to 60 times a second. A headset
needs a picture that answers your head at once, every time you move it. PenguinScreen2 closes that gap in
four steps, called **views**. Each view builds on the one before it and asks more of the game. A game's
profile names the views that game can do, the game starts in the highest one, and you can pick another in
the VR quick menu.

| View | What you get | What it needs from the game |
|---|---|---|
| **Screen** | A large virtual screen that stays in place as you look around. | Nothing: every PS2 game gets this. |
| **Screen with depth** | Real 3D on that screen: each eye gets its own picture, drawn from the game's own geometry. | A profile tuned for that game's depth. |
| **Screen with head look** | Your head turns the camera inside the game. | A profile that lets your head drive the game's camera. |
| **World projection** | Each picture is shown at the angle the game drew it, so the game's world stays in place as you turn your head. | A field of view we can drive to fit the headset, and enough frames a second to hold up when the picture is all you see. |

**Why a screen, and not a full VR world for every game.** In a headset, comfort comes down to one thing:
what you see has to move with your head at once. Take a game that draws 20 pictures a second through a
fixed view - King's Field IV is one - and fill your vision with it, and every turn of your head would
wait on the game. So the game's picture goes on a screen that is a fixed object in the room.
The headset redraws that screen at its own full rate whatever the game is doing, so looking around is
always smooth. Head look then steers the game's camera inside the screen, and the game catches up at its
own pace. That is how a 20-frames-a-second game gets real head tracking you can play in comfort. The views
are comfort levels as much as feature levels: each game sits at the highest one it can hold.

**What the curved screen gives, and what it costs.** The curved screen wraps the picture around you. With
head look, that is the closest a fixed-view game gets to standing in its world: King's Field IV on a
wraparound screen, in 3D, with your head turning the camera and the headset's own controllers working as
the PS2 pad (PadXR). The cost is 3D depth. A game draws a fixed slice of its world, and a wide wraparound
stretches that slice across far more of your vision than the game drew. Depth cannot stretch with it,
because far-away objects can never be drawn further apart than your own eyes. So 3D depth is tuned for
the default screen and is at its best there. Wrap much wider and the 3D gives way: it looks flatter, or
distant objects start to double. Games whose field of view we can drive are different: in those views the
game draws a wider slice to match the screen. [`GAMES.md`](GAMES.md) lists them as "the game's field of
view matched to the headset".

**A game can move up.** Profiles are plain files you can read and edit (`QUICKSTART.md`, section 6). When
someone finds a game's field-of-view value, or a patch that raises its frame rate, that game can be given
the next view. A game that plays on the screen today is not stuck there.

## What you need

- A PC (SteamOS or desktop Linux) and a standalone headset served by
  [WiVRn](https://github.com/WiVRn/WiVRn) or another OpenXR runtime - see
  `STACK.md` for the exact versions this release was built
  against. Every headset and host we know about, and how to connect each one:
  [`DEVICES.md`](DEVICES.md).
- **A PlayStation VR2 instead?** It connects by cable through Sony's PC adapter, with no WiVRn and no phone app. Follow
  [`PSVR2.md`](PSVR2.md): the flatpak uses Monado, the AppImage uses SteamVR on Linux.
- **Your own PS2 BIOS, dumped from your own console.** No BIOS, game images,
  or copyrighted game data are included or downloaded - ever.

**Two downloads, two headset paths.** `launch-vr-session.sh` is the flatpak's launcher: it serves Quest-class headsets
over WiVRn, the PlayStation VR2 through Monado and the RayNeo Air 3s display glasses through the same Monado, and
players 2 to 4 are always WiVRn (see [`DEVICES.md`](DEVICES.md)). It never
uses SteamVR. The **AppImage** is the SteamVR path: it uses whichever OpenXR runtime is active on your PC, so start it with
`--vr` while SteamVR is running, and it is the build to add to Steam as a non-Steam game (a flatpak is not the thing to put
in Steam). One headset per path; [`DEVICES.md`](DEVICES.md) lists every headset, [`PSVR2.md`](PSVR2.md) both PS VR2 routes.

**Multi-seat VR multiplayer (experimental, Linux).** Several players, each in their own headset. **Split shared
screen** works with every PS2 game: one game, and player 1's picture is sent to the second player's headset too, so any
two-player game can be played with two headsets, no split layout needed. **Split split screen**: one game, and each
player gets their own half of its split screen. **Multi emulator**: each player runs their own emulator with their own
game file. [`DEVICES.md`](DEVICES.md) has the setup.

## Fully offline by design

PenguinScreen2 never phones home on its own - no update checks, no telemetry,
no analytics. The handful of optional online features (cover-art and font
downloads) only touch the network if you explicitly ask them to. Everything it
needs to run ships in the box, including VR profiles for the launch games. 

Additional per-game profiles are single files - drop them into your
profiles folder and they're live on next boot.


## Mods 

**Conversions the community wrote** A total conversion boots with the serial of the game it was built from. PenguinScreen2 tells those discs apart 
by CRC, lists them under the mod's own name and version, and offers the settings that disc needs such as Extended RAM, the matching texture pack for that game only, or other mod requiremnets. A small YAML file of ours (or yours) is what makes the emulator treat it as that mod.

Same shape as VR profiles: one versioned file per patch or conversion, drop it in your `vrmods` folder, live on next boot.   

**Patches we wrote.** NASCAR Thunder 2004 - The retail cockpit is a forward view only. PenguinScreen2 clips the vehicle cage, then draws your own car around you (the game normally hides it in cockpit view) and blacks out the inside of the shell. You sit in the cabin instead of looking at the back of the livery. The original window net stays, with more of the same squares so a look left still has net. 

A typical PS2 cheat (a pnach) is a poke into the Emotion Engine, the CPU. This patch also rewrites VU1, the chip that transforms and draws the car - that is how the cage can clip and the interior can go black without a custom emulator.

We license the patches we wrote. We do not license anyone else's conversion or texture pack, and we do not ship them.



## Install

From the release page download the **flatpak** (SteamOS-tuned; runs on any
Linux with flatpak installed). A **source archive** of this exact tree is
there too if you'd rather build it yourself (see `STACK.md`).

**1. Install the emulator** (user scope - no root, works on a stock Steam
Deck in Desktop Mode):

    flatpak install --user -y ./PenguinScreen2-*.flatpak

The first install downloads about 1 GB of shared KDE runtime from Flathub -
one time only; a long progress bar here is normal. No other extension is
required. Reinstalling or upgrading? Add `--reinstall`.

**2. One-time VR setup** (from this folder):

    bash setup-configure-deps.sh

Installs the [WiVRn](https://github.com/WiVRn/WiVRn) streaming server (user
scope, from Flathub), creates the two drop folders below, and fetches `adb`
for the wired USB-C headset link. On the **headset**: install the free WiVRn
client from the store (Meta Horizon Store for Quest).

**3. Drop in your own files** - found automatically at next launch:

    BIOS (dumped from your console)  goes in  ~/PS2-BIOS
    games (.iso/.chd/.bin+.cue ...)  goes in  ~/PS2-Games

**4. Play in VR:**

    bash launch-vr-session.sh

It starts the VR link, prints this machine's IP address and the one-time
pairing PIN, walks you through pairing, then launches the emulator. In the
headset's WiVRn app, connect **by IP** (SteamOS ships with auto-discovery
blocked; `bash enable-vr-discovery.sh` is the optional opt-in to fix that -
re-run it after each SteamOS update). **Steam Deck: Use a USB-C Cable** - 
wireless streaming is not supported on the Deck (headset Developer Mode required for the cable). 
Docked Ethernet is the desktop-class path.

**5. No headset handy?**

    flatpak run com.penguinvrlabs.penguinscreen2

runs it as a normal flat PS2 emulator.

## Windows

Windows is supported, and supported less than Linux. Linux and SteamOS come first; Windows gets what carries over,
one release behind.

- **The Windows download is one program, `pscreen2-qt.exe`, with VR built in.** Started on its own it plays on a
  monitor with VR off. Double-click `launch-vr-session.bat` to start it with VR on.
- **VR on Windows talks to SteamVR only**: no WiVRn, no Monado, no PS VR2 driver, and no multi-seat (one headset, one
  player in VR). Make SteamVR your OpenXR runtime first (SteamVR, Settings, Developer, "Set SteamVR as OpenXR
  runtime"); the launcher warns when another runtime is active.
- Expect less hand-holding: the guides, the launcher's checks and the games list are written against Linux. If something
  is wrong on Windows, open an issue with the game and the log, and we fix Windows after Linux.

The full guided walkthrough, per-game expectations, and known issues:
`QUICKSTART.md` and `KNOWN-ISSUES.md`, shipped alongside this file. Games and
their VR features: `GAMES.md`. Headsets, the Steam Deck, the PS VR2 and how to
connect each: `DEVICES.md`. (USB
install-kit users also get a generated `INSTALL.txt` tailored to the exact
kit contents.)

## Credits

- AudioXR (voice commands in VR): Johnathan Popa ([@jpopo713](https://github.com/jpopo713))
- README improvements: Ali Alam ([@AliAlamUTD](https://github.com/AliAlamUTD))

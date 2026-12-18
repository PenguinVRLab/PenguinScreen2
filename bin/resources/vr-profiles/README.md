# VR profiles

One file per game, named by the disc serial (`SLUS-20851.yaml`). A profile
holds the VR tuning for that game: where the virtual screen sits and how much
stereo depth the picture gets. The profiles are licensed separately from the
emulator; see `LICENSE.md` in this folder.

## Changing a profile

Do not edit the files here. They are replaced on every update and are
read-only in a flatpak install.

1. Copy the game's file into your **user profiles folder**. The emulator
   creates that folder on first use and leaves a short note in it, along with
   an example, `SLUS-20851.yaml.example` (Ace Combat 5). Only files that end
   in `.yaml` are loaded, so the example changes nothing until you copy it to
   `SLUS-20851.yaml`.
2. Edit the copy. A user file overrides the shipped file for the same serial,
   whole file for whole file.
3. A log line containing `user profile overrides shipped` confirms your copy
   is in effect. It appears whenever the profiles are loaded: when the
   emulator starts, and again after you change a profile file.

To go back to the shipped profile, delete your copy. While your copy of a
game's profile is in your folder, updates to that game's shipped profile do
not reach you.

Older versions put a live copy of `SLUS-20851.yaml` in your folder for you.
If you never edited it, it is renamed to `SLUS-20851.yaml.old-seed` so the
shipped profile applies again. If you edited it, it is yours and stays in
effect.

Every profile is checked at launch. An invalid file is reported in a dialog
that names the file and the reason, and that one game falls back; other games
are unaffected. Keys the emulator does not know are ignored, so a newer profile
still loads on an older build.

## File layout

```yaml
SLUS-20851:              # the disc serial; must match the file name
  name: "Ace Combat 5: The Unsung War"   # display name
  crcs: [0x39B574F0]     # optional: only apply to these disc CRCs (hex)
  tier: stereo           # screen | stereo | immersive
  screen: { ... }        # where the virtual screen sits
  stereo: { ... }        # depth tuning
```

`tier` states what the profile is meant to provide: `screen` is a flat virtual
screen, `stereo` adds per-eye depth, `immersive` adds a head-driven camera. It
is a label: it does not switch anything on or off. A value outside those three
rejects the profile.

`tiers` names the views the profile offers, in any order: `screen`,
`stereo` (depth), `immersive` (the screen with the profile's head tracking)
and `projection` (world projection). This list is what the emulator uses;
`tier` above is an older single value it does not read. The game starts in the
highest view named, and the VR menu lists them all so you can pick another for
that game. A view whose block is missing, or a word the emulator does not
know, is skipped with a warning; the profile still loads. An older profile
file with no `tiers` offers one view, the one it had before: the screen with
head tracking if it has head tracking, else the screen with depth, else the
screen.

```yaml
  tiers: [projection, immersive, stereo]
```

### Mods that share a serial

A total-conversion mod usually boots with the serial of the game it was built
from, so one serial can hold a list of variants instead of a single profile.
Each entry in the list is a whole profile; the emulator picks the one whose
`crcs` contains the running disc's CRC, and otherwise the one entry without
`crcs`:

```yaml
SLUS-21214:
  - name: "NCAA Football 06"   # no crcs: any other disc with this serial
    tier: stereo
  - name: "NCAA Next 26"       # only the disc with this CRC
    crcs: [0x12345678]
    basedOn: SLUS-21214        # which game it was built from (information only)
    requires:
      extraMemory: true        # needs Extended RAM to run
    recommends:
      textures: "SLUS-21214"   # the texture pack that belongs with it
```

At most one entry may leave out `crcs`, and a CRC may appear in only one entry;
otherwise the file is reported as invalid at launch. `requires` never changes a
setting by itself: when a disc needs something that is off, the emulator asks
whether to turn it on for that game only, and the change is saved in that game's
own settings.

## `screen`: the virtual screen

| Key | Meaning |
|---|---|
| `distance` | metres in front of you |
| `height` | metres above the floor |
| `follow` | `head` keeps the screen in front of you as you turn; `world` leaves it fixed in the room |
| `arc` | curve of the screen in degrees; below `5` the screen is flat. Needs a VR runtime with cylinder-layer support, otherwise the screen is shown flat |

A `distance`, `height` or `arc` written here wins over the matching slider in
the settings window for that game. Leave a key out to keep it adjustable from
the settings window.

## `stereo`: depth

| Key | Meaning |
|---|---|
| `separation` | how far apart the two eyes' images are pushed. Larger is deeper. Start small: in the shipped profiles the values directly under `stereo:` (outside `scenes`) run from `0.007` to `0.02` |
| `convergence` | the depth that sits exactly at the screen surface. Content nearer than this stays at the screen; content beyond it goes into the screen. The useful range depends entirely on the game: in the shipped profiles the values directly under `stereo:` run from `0.005` to `6.0`, so adjust from the shipped value and do not copy one game's number to another |

Depth goes *into* the screen, never out toward you, as long as `separation`
is positive. The emulator does not check its sign, and a negative value turns
the depth inside out. A negative `hudCollimate` `disparity` (below) likewise
places aiming marks in front of the screen; it is accepted with a warning. Keep
both positive.

If far scenery looks doubled or is uncomfortable to look at, lower
`separation`. If the whole picture looks flat, raise it, or lower
`convergence`. This applies to the plain pair; when a depth map is in use,
adjust the map's own values instead (see below).

### Different depth for different parts of a game

One `separation` / `convergence` pair rarely suits both gameplay and menus, or
both a cockpit and the world outside it. Two tools cover that.

**`scenes`** switches the pair when the game changes state. The shipped
profiles use this for menus and alternate camera views. Each rule has a `when`
block that identifies the game state; leave those as shipped. The values you
can adjust are each rule's own `separation` and `convergence`. A rule that
leaves one out inherits the base value. The first matching rule wins.

A rule can also carry `holdVsyncs`, a whole number of screen refreshes (60 a second
on NTSC games, 50 on PAL) for which the rule stays in force after the game
state it watches has ended. Some games end that state a moment before the
picture changes, so a menu can show depth while it fades out; `holdVsyncs` covers
that gap. It can be 0 to 120, and leaving it out means 0. With it, depth comes
back that many refreshes later than without it, after the usual 3. A value
that is not a whole number written in plain digits (such as `1.5`, `-1`, `030`
or a list), a value out of range, a second `holdVsyncs` on the same rule, or a
`holdVsyncs` on a rule that sets no values of its own, is reported in the log and
ignored. A whole number in quotes, such as `"30"`, is read as that number.
Loading a save state ends a hold: the rule is checked again at once.

**`map: bands`** gives each depth range its own setting, so near objects and
the distant world can both have comfortable depth at once:

```yaml
stereo:
  map: bands
  splits: [...]          # where one band ends and the next begins, near to far
  bands:                 # exactly one more entry than splits; first is nearest
    - { conv: 2.0, sep: 0.008 }
    - { conv: 2.0, sep: 0.006 }
    - { conv: 8.0, sep: 0.009 }
```

At most 3 splits and 4 bands. `sep` must be greater than 0 and `conv` must not
be negative. The joins between bands are worked out for you so depth stays
continuous. An invalid band set is reported in the log and ignored: in the
block directly under `stereo:` the game falls back to the plain `separation` /
`convergence` pair, and in a scene it falls back to whatever the block under
`stereo:` uses. A band set that exceeds the
comfort budget is loaded with a warning.

`map: log` is a smooth alternative with no band edges:

```yaml
stereo:
  map: log
  log: { w0: 2000, w1: 22000, dfar: 0.02 }   # near anchor, far anchor, depth reached at the far anchor
```

`w1` must be greater than `w0`, `w0` greater than 0, and `dfar` must not be
negative.

While `map` is `bands` or `log`, the plain `separation` / `convergence` pair is
not used, in the base block or in a scene: adjust the band or `log` values
instead. The plain pair takes over only if the map is invalid.

### HUD aiming marks: `hudCollimate`

Flat HUD elements stay at the screen surface, which is right for text. Aiming
marks such as a target bracket are easier to use when they sit at the depth of
the thing they surround. `hudCollimate` moves matched HUD draws to a fixed
depth.

`disparity` is that depth. Values above `0.0135` load with a comfort warning,
and values above `0.01815` make the emulator ignore the `hudCollimate` block;
the rest of the profile still loads. The `rules` list selects which HUD
draws are affected and is specific to each game; leave it as shipped. This
feature works on the Vulkan renderer only.

## `fov`: how wide the game itself draws

Some profiles set the **game's own field of view** - how much of the world the
game draws, per view. Matched to the screen's width, a turn of your head shows
more world at its true size instead of the edge of a picture.

Each lever names a number inside the game, and a calibration of at least two
measured points says what that number means in degrees. Each scene says which
view it applies to and what it should look like:

| Key | Meaning |
|---|---|
| `target: screen` | match the screen you are being shown. This is the one to use |
| `target: game` | leave the game's own view alone. This is also what happens in any view no scene covers |
| `target: 90` | a field of view in degrees |
| `target: { widen: 1.2 }` | widen whatever the game draws, keeping its own zooming |
| `ramp` | seconds to ease from one view to the next; `0` changes instantly |

The emulator gives the game its own value back when you leave a scene, when you
switch VR off, and when the game changes. **VR, then Game field of view** in the
settings window turns the whole feature off.

Changing the addresses or the calibration needs the measuring tools; changing
`target` and `ramp` is safe to try. A mistake anywhere in this block stops that
profile from loading, with a message naming what is wrong - it never loads half
a field of view.

## Everything else

Shipped profiles also contain `camera`, `writes`, `guards`, `base` and similar
blocks. These tie the profile to one specific game build and are not
documented here. Changing them can crash the game or corrupt a session. Leave
them exactly as shipped.

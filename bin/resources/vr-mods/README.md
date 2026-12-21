# vr-mods: fixes and total conversions, one versioned file each

`vr-mods/` holds three kinds of entry:

- **`kind: fix`**: a fix to a disc's own code or microcode, applied by the emulator like a pnach whether VR is on
  or off.
- **`kind: conversion`**: data about someone else's total conversion: whose it is, the discs (CRCs) that are it,
  its own full VR profile, and what it requires. The game list shows the mod's name and version. The mod itself
  belongs to its authors, never to us (`LICENSE.md`).
- **`kind: feature`**: a switch for code that lives in the emulator itself. It carries no memory writes. A build
  implements each feature at one version and refuses a feature file it does not implement ("this build has no
  feature <name> v<N>"); this build implements none yet.

Kill switch for the fixes: set `PCSX2_VR_MODS=0` in the environment.

## Files

```
vr-mods/<SERIAL>/<name>--v<N>.yaml                              shipped with the emulator
<data folder>/vrmods/<SERIAL>/<name>--v<N>.yaml                 yours; replaces a shipped file of the same <SERIAL>/<name>
```

- **The version is in every file name, no exception, and it is one whole number.** `<name>` is lower-case words
  joined by single hyphens; then `--v` and a whole number from 1 with no leading zero (`cockpit-fix--v1.yaml`,
  `cockpit-fix--v2.yaml`, `some-conversion--v10.yaml`). Dotted or lettered versions (`--v1.1`, `--v1a`) are refused.
- **The newest version runs.** With several versions of one `<name>` installed, only the highest number loads; the
  others are listed at launch as not loaded. A released file never changes: every change ships as a new version.
- **`enabled: true` or `enabled: false` is required in every file**, exactly those two words. It records whether
  the mod is on. Your copy of a file (same name, in your folder) is how you switch a shipped mod; your switch for
  an older version carries to the newest one. If your copy differs from the shipped file in anything but
  `enabled:`, the log says so.
- **The folder is the serial the disc boots with**, and the entry's top key must be that serial.
- **One entry per file.** A second version is a second file.
- **Enable one version at a time.** Two enabled files for one game that write the same `ee` word (or the same VU1
  micro bytes), or where a guard of one reads a word the other writes, refuse each other: neither applies, and the
  log and the screen name both files and the address.
- **`version:`** in the entry must equal the file name's number. A conversion's `mod.version` is its authors' own
  version, written as they write it.
- **`restart_required:`** (`true` or `false`, left out `true`): whether switching the mod needs a restart. The
  Mods menu says "requires restart" under a mod exactly when its file says `true`.
- **`name:`** is a short title of at most 40 characters: what the mod is, in a few words, with no game name, no
  credit and no description of how it works. A longer name still loads (the log says so) and the Mods menu cuts it.
- **`description:`** (optional) is one plain sentence of at most 100 characters saying what the player gets. The
  Mods menu shows it under the name and cuts a longer one. A list or a map there is left out, and the log says so.
- **`origin:`** says whose work the entry is: `PenguinVR` (exactly that) for our own work, or the authors' names as
  plain text (`origin: "Jane Doe and John Roe"`). When nobody knows who wrote it, it may say so in plain text
  (`origin: "unknown (a 2003 forum tweak)"`). The older form, a map naming the tweak and its authors
  (`origin: { name: "...", by: "..." }`), still loads. An empty `origin:`, a list, or a map without both `name` and
  `by` is refused. Every file shipped with the emulator says `origin: PenguinVR`. The menu does not show it.
- **`dependencies:`** names the mods (of the same game) this one needs, each with a version range in npm's syntax:
  `dependencies: { other-fix: ">=1" }`; also `2`, `^1`, `~1`, `1 || 3`, `1 - 3`, `*`. Each version N reads as
  N.0.0. A mod that is on turns its switched-off dependencies on at launch (the screen and log say so, and your copy
  records it). A mod is refused when a dependency is not installed, is refused itself, has no version in range, would
  write the same place as a mod that is on, or depends on itself through a cycle.
- A file that breaks any of these is refused and listed at launch, like a broken VR profile.

## Schema: a fix

The addresses below are placeholders, not taken from any real entry.

```yaml
SLUS-XXXXX:                       # the folder's serial
  - name: "Short title"           # at most 40 characters; shown in the menu and the log (a one-item list or a plain map, either)
    description: "What the player gets, in one sentence."   # optional, at most 100 characters
    origin: PenguinVR             # PenguinVR for our own work, else the authors' names as text
    kind: fix
    version: "1"                  # = the file name's number
    crcs: [0x12345678]            # the RUNNING ELF's CRC; omit = any ELF of this serial
    enabled: false                # REQUIRED: true or false; false keeps the entry on file but never applies it
    restart_required: true        # optional (left out: true)
    dependencies: { other-fix: ">=1" }   # optional: mods of this game it needs, npm-style ranges
    patches: ["Section name"]     # optional: pnach sections of this game (the community patches archive) the entry
                                  # switches on while it is on, and needs: without them it does not apply. The game's
                                  # own Patches page still wins (unticked there = off).
    settings: { eeCycleRate: 1 }  # optional: the EE Cycle Rate it ships with (-3..3), shown in the game's Properties
    netplay:                      # where it may run; REQUIRED on a shipped file (offline only without it)
      effect: screen_only         # screen_only | respecting | changing (optional)
      runs_in: [offline, lan]     # a non-empty list from offline, lan, online
      # (the old word for screen_only was `local`: a file that still says it loads the same, with one log note)
      gate: { address: 0x00100008, lan: 0x1, online: 0x2 }   # REQUIRED when runs_in lists one of lan/online
      roles: [host]               # optional: host or joiner; one role REQUIRES gate.role:
      # gate: { ..., role: { pointer: 0x0010000C, offset: 0x4, host: 0x95, joiner: 0x96 } }   (or address:)
      # both_must_run: true       # REQUIRED (true or false) for effect: changing in lan/online; true ships enabled: false
      # online_approval:          # REQUIRED when runs_in lists online and the effect is not screen_only:
      #   - { service: "the service", by: "its owner, who approved this mod" }
    guards:                       # EE words that must hold before the `ee` words are written
      - { address: 0x00100000, equals: 0x00000000, width: 4 }   # width 1, 2 or 4
    vu1:                          # VU1 microcode, written into micro memory (any number of patches)
      - micro: 0x3000             # byte address, 8-aligned; the patch must fit below 0x4000
        match:                    # REQUIRED: the program this patch extends, by its own words
          - { micro: 0x0800, words: [0x00000000, 0x00000000] }
        words: [ ... ]            # lower, upper pairs (whole instructions)
    ee:                           # EE words re-asserted every vsync (like pnach `patch=1`)
      - { address: 0x00100004, value: 0x00000000, original: 0x00000000 }
```

A game with no LAN or online play can say so in one file beside its mods, `<SERIAL>/game.yaml` (a property of the
game, not a mod), holding exactly `network: none`. For such a game the network adapter setting is ignored: every one
of its mods runs as offline, nothing is held and no "is off: the network adapter is on" line is shown. Any other key
or value refuses the file (logged) and the game is treated as one with network play. Your own folder may hold one for
a serial too; it wins over the shipped one. A shipped game marked `network: none` ships no mod whose `runs_in` lists
`lan` or `online` (a build test checks it).

Every number is hex, and is read whole: nothing may follow its digits (`0x0038333X` is refused, not read as
`0x0038333`). With the network adapter off a mod needs `offline`; with it on, `lan` or `online` (the emulator
cannot tell the two apart at boot, so a mod listing one of them must check the game's own word, named in `gate`).
Gate and role words are logged at runtime when they show a mode or role the mod excludes; nothing is switched off.
On a LAN connection each emulator sends the other its applied mods, its timing settings (EE cycle rate and skip,
speed, frame limiter, GameDB patches on or off) and its active patches and cheats, and logs every difference. A mod
both machines must run (`both_must_run: true`) is named loudly when the other side does not have it.

## Schema: a conversion

```yaml
SLUS-XXXXX:
  kind: conversion
  version: "1"                    # = the file name's number (some-conversion--v1.yaml)
  enabled: false                  # REQUIRED: switches its fixes (below)
  name: "Some Conversion 1.0.0"   # required in a shipped file: its VR profile's name and notes, the same
  notes: "what this entry is"     #   keys as a vr-profiles entry (the game list still shows mod.name)
  mod:                            # whose mod it is (required)
    name: "Some Conversion"       # the game list shows "Some Conversion (v1.0.0)"
    version: "1.0.0"              # the authors' own version, as they write it
    by: "its authors"             # never us
    url: "https://..."            # optional
  crcs: [0x........]              # required, non-empty; no CRC of the serial's own profile may repeat here
  requires: { extraMemory: true } # offered to the user at boot, never applied silently
  stereo: { ... }                 # its own full VR profile, the same keys as a vr-profiles entry;
  camera: { ... }                 #   nothing is inherited from the base game's profile
  fov: { ... }
  fixes:                          # optional: patches for this conversion, the fix schema without kind/version
    - { name: "...", guards: [...], vu1: [...], ee: [...] }   # they apply to this conversion's crcs only
```

Every number is hex (with or without `0x`). An invalid fix inside an otherwise valid file is skipped with a
warning naming the file and the reason.

**A CRC selects one conversion.** When a conversion in your folder lists a CRC that a conversion shipped with the
emulator also lists, yours serves that CRC, whatever the two files are named:

- Your file replaces the shipped one **whole** for that CRC. Nothing of the two is merged: the disc gets exactly the
  profile your file describes.
- The shipped file keeps serving every CRC your file does not list (the rule is per disc, not per file). A shipped
  file left with no CRC of its own is not loaded.
- It is not an error and makes no load issue. The log says so in one line per shared CRC:
  `(VR) ProfileDB: <your file> (v<your mod.version>) replaces the built-in <shipped file> (v<its mod.version>) for CRC 3293EB6A.`
- Two files in your folder that list one CRC are still refused, and so are two shipped files: the second one read
  (by folder and file name) does not load, and the log says `(VR) ProfileDB: <file>: CRC <crc> is already listed for
  <SERIAL>.` A conversion that lists a CRC the serial's own VR profile lists is refused the same way.

**A fallback conversion (`fallback: true`).** A conversion in your folder may say `fallback: true` (exactly true or
false; left out, false). It then serves a CRC only when no other file lists it, and never replaces anything:

- A shipped conversion, a file of your own without `fallback:`, or the serial's own VR profile that lists the same CRC
  serves it instead. The log says so in one line per CRC:
  `(VR) ProfileDB: <fallback file> (v<its mod.version>) is a fallback: <the other file> serves CRC 3293EB6A.`
- It keeps serving every CRC no other file lists. A fallback left with no CRC of its own is not loaded, and that is
  not a load issue.
- If two fallback files list one CRC and no other file does, neither serves it: each file gets an "is already listed"
  load issue for that CRC and keeps every other CRC it lists. If another file also lists the CRC, that file serves
  it and both fallbacks step aside, with no load issue. The order of the file names never changes the result.
- A fallback never replaces anything by name: a fallback file with a shipped file's name, or the same mod at any
  version, is left out and the shipped file loads.
- A fallback file's `fixes:` apply only on the discs it serves.
- A shipped file may not say `fallback: true`, and neither may a fix or a feature.
- A launcher can write such a file for a mod version this emulator does not know yet, and leave it in place: once a
  later version of the emulator ships its own file for that disc, the shipped one serves and the launcher's steps
  aside. Older versions of the emulator ignore the key, so there the file replaces the shipped one as above, and when
  two of your own files list one CRC the first by file name serves it.

## How a `vu1` patch is applied

- **Shadow copy:** every VIF1 `MPG` upload updates a shadow of VU1 micro memory.
- **When it is written:** after an upload, a patch is written if all of its `match` signatures hold in
  the shadow and the patch is not already there.
- **How it is written:** through the path the upload itself took, so the microVU cache sees it and the game's
  next `MSCAL` can run it.
- **Why the signatures are required:** they keep a patch out of a program it was not made for. Sign every
  routine the patch calls or jumps into.
- **Re-application:** a patch that a later upload overwrites is written again on the next matching upload.
- **After a save state load:** every patch is written again.

## How an `ee` word is applied

Every vsync, for the running game: if every guard holds, each word that differs is written. Re-asserting
each vsync is what makes a word survive a loader writing its data after the code, which a one-shot write does
not. Nothing is restored on a game change: that memory belongs to the next program.

## `at:` and `width:` (read, not applied yet)

A fix may locate its words by a region of the game's memory instead of by `find:`, the form PenguinBox uses:

```yaml
    at: { address: 0x00123400, length: 0x40, sha256: <64 hex digits> }
    ee:
      - { offset: 0x0, value: 0x24020001 }
      - { offset: 0x6, value: 0x1234, width: 2 }   # width 1, 2 or 4 (left out: 4), only under at:
```

`length` is 4 to 0x1000 bytes inside one 4 KiB page; `sha256` is the region's digest in the unchanged game, with the
bytes the file's words write taken as zero. Words under `at:` say `offset:`, carry no `original:` and lie inside the
region; a fix with `at:` has no `find:` and no `guards:`. This build reads such a file and checks it, but does not
apply it yet: the log and the Mods menu say "Uses at:, which this build reads but does not apply yet".

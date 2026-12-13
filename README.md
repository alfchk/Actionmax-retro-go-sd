# VHS core (formerly Action Max) for Game & Watch Retro-Go SD

A dynamic core for [Game & Watch Retro-Go SD](https://github.com/sylverb/game-and-watch-retro-go-sd)
that plays the **VHS interactive games** of the late 1980s on the Nintendo Game & Watch:

- the 5 **Action Max** light-gun tapes (Worlds of Wonder, 1987): the D-pad replaces the light gun;
- the 5 **Captain Power and the Soldiers of the Future** tapes (Mattel, 1987) and the 6 **Video Driver**
  tapes (View-Master, 1988), through their **Singe** versions (tape video + Lua script) by Widge,
  played by the Singe engine built into the core.

Videos are re-encoded on a PC to 320×240 / 24 fps with `tools/actionmax_tool.py` into one `.gwld`
file per tape. **No videos are provided**: you need your own copies of the games.

### Why the new name (VHS)

The core started with the Action Max tapes only, so it was called **Action Max**. Since v1.1.0 it also
plays Captain Power and Video Driver, which are not Action Max games: what all these games share is
that they are **interactive VHS tapes**. The launcher tab is therefore now called **VHS**, with a VHS
logo and a cassette icon.

Nothing else changes: the file is still `/cores/actionmax.bin`, the games stay in `/roms/actionmax/`
and the covers in `/covers/actionmax/`, so an existing SD card keeps working after the update.

---

## Compatible games, by system

### Action Max

Worlds of Wonder, 1987 — light-gun tapes, played by the Action Max player of the core.

| Game | Framefile | Status | Controls |
|---|---|---|---|
| 38 Ambush Alley | `38ambushalley.txt` | ✅ Playable | D-pad aim, A/B fire |
| Blue Thunder | `bluethunder.txt` | ✅ Playable | D-pad aim, A/B fire |
| Hydrosub 2021 | `hydrosub2021.txt` | ✅ Playable | D-pad aim, A/B fire |
| Sonic Fury | `sonicfury.txt` | ✅ Playable | D-pad aim, A/B fire |
| The Rescue of Pops Ghostly | `popsghostly.txt` | ✅ Playable | D-pad aim, A/B fire |

### Captain Power and the Soldiers of the Future

Mattel, 1987 — Singe versions by Widge.

| Game | Framefile | Status | Controls |
|---|---|---|---|
| Captain Power (Skill 1) Future Force Training | `cpower1.txt` | 🚧 Starts on the console | D-pad aim, A fire, B hold = shield |
| Captain Power (Skill 2) Bio-Dread Strike Mission | `cpower2.txt` | 🚧 Work in progress | D-pad aim, A fire, B hold = shield |
| Captain Power (Skill 3) Raid on Volcania | `cpower3.txt` | 🚧 Work in progress | D-pad aim, A fire, B hold = shield |
| Captain Power (Skill 4) Lord Dread Strikes Back | `cpower4.txt` | 🚧 Work in progress | D-pad aim, A fire, B hold = shield |
| Captain Power - Greatest Hits | `cpowergh.txt` | 🚧 Work in progress | D-pad aim, A fire, B hold = shield |

### Video Driver

View-Master, 1988 — Singe versions by Widge.

| Game | Framefile | Status | Controls |
|---|---|---|---|
| Video Driver - California Chase | `calichase.txt` | ✅ Playable | D-pad steer, A / B game buttons |
| Video Driver - Halahara Touring | `halahara.txt` | 🚧 Work in progress | D-pad steer, A / B game buttons |
| Video Driver - I am a Patrolman | `patrolman.txt` | ✅ Playable | D-pad steer, A / B game buttons |
| Video Driver - Police Pursuit | `pursuit.txt` | 🚧 Work in progress | D-pad steer, A / B game buttons |
| Video Driver - Road Racer | `roadracer.txt` | 🚧 Work in progress | D-pad steer, A / B game buttons |
| Video Driver - Seaside Drive | `seaside.txt` | 🚧 Work in progress | D-pad steer, A / B game buttons |

✅ tested on the console, works well · 🚧 Starts on the console: menus, intro and crosshair work, the fights have not been fully checked yet · 🚧 Work in progress: works on the PC test bench, not yet tested on the console

---

## Installation

1. Use the Retro-Go SD firmware **v2.0 or later** (dynamic cores).
2. Copy `actionmax.bin` to `/cores/` on the SD card. The launcher shows a **VHS** tab
   listing `/roms/actionmax/*.gwld`.
3. Convert your games (below) and copy everything from the `out` folder to `/roms/actionmax/`.

SD card layout:

```
/cores/actionmax.bin
/roms/actionmax/Title.gwld      converted video
/roms/actionmax/Title.gwli      clip index            (Captain Power / Video Driver)
/roms/actionmax/Title.gwlp      Singe pack            (Captain Power / Video Driver)
/roms/actionmax/Title.txt       game identifier       (Captain Power / Video Driver)
/covers/actionmax/Title.img     menu cover (optional)
```

A `.gwld` alone is played as an Action Max tape; a `.gwld` with a `.gwlp` of the same name
is played as a Singe game.

---

## Converting the games (`tools/`)

| File | What it is |
|---|---|
| `actionmax_tool.py` | the converter: Action Max, Captain Power and Video Driver only |
| `gwld_tool.py`, `luabc.py`, `luac_gw.exe` | used for the Singe packs of Captain Power / Video Driver |

Requirements: Python 3, `ffmpeg` and `ffprobe` in the PATH; for Captain Power / Video Driver also
`pip install numpy pillow`. Keep the four files of `tools/` together.

```
python actionmax_tool.py path\to\folder
```

The folder (and its sub-folders) is searched for:

- **Action Max**: the Daphne / Hypseus layout (for example the `actionmax` folder of
  [hypseus_singe_data](https://github.com/DirtBagXon/hypseus_singe_data)): one framefile per game
  (`38ambushalley.txt`, …) plus the `.m2v` videos and `.ogg` sounds it lists. The Action Max intro is
  kept, the Singe menu video (`video_menu`) is not.
- **Captain Power / Video Driver**: the games as distributed for Hypseus Singe: framefiles
  (`cpower1.txt` … `cpowergh.txt`, `calichase.txt` … `seaside.txt`), the `video` folder and the
  scripts (`captainpower.zip` / `videodriver.zip`, or unzipped). Each tape gives a `.gwld` (video),
  `.gwli` (index), `.gwlp` (Singe pack: scripts, images, sounds, target map) and `.txt` (id),
  named after the tape (e.g. `Video Driver - Road Racer`).

Files already in `out` are skipped (delete them to convert again). A tape takes a few minutes and a
few hundred MB on the SD card.

What the conversion does: the clips are joined in tape order, resampled to 24 frames per second and
scaled to 320×240, each frame stored as a JPEG with its sound block (mono 22050 Hz), all in one file
so the core reads one block per frame. For Captain Power the converter also records which areas of
the picture flash (the targets the toy guns detected) so that hits work on the 24 fps video.

---

## Controls

**Action Max**

| Button | Action |
|---|---|
| D-pad | move the crosshair (it speeds up when held) |
| A or B | fire |
| START | pause / resume |
| SELECT | hold 2 seconds to restart the tape |

As on the real Action Max, a shot only counts while the sensor light in the bottom right of the
picture is lit, and only if the crosshair is on the bright target spot. The crosshair flashes green
on a hit (with a beep) and red on a miss. The top line shows hits, shots and accuracy.

**Captain Power**: D-pad = crosshair, A = fire, B held = shield, START = start, SELECT = coin.

**Video Driver**: D-pad = steering, A and B = the game's buttons, START = start, SELECT = coin.

---

## Building

With Docker Desktop running:

```
docker run --rm -v "%cd%:/opt/workdir" -w /opt/workdir sylverb/retro-go-sd-builder:v1.5 make -j4 PROJECT_KIND=core
```

(or `make docker`). The result is `actionmax.bin`.

Layout of the sources:

- `src/main.c` — entry point: Action Max tape, or Singe game when a `.gwlp` pack is present
- `src/actionmax.c` — Action Max player (video, light gun on the D-pad)
- `src/ld/` — Singe player and engine (Lua 5.1, TrueType text, sprites, sounds); `rom_stub.c`
  replaces the arcade boards, not needed here
- `sdk/` — Retro-Go SD core SDK
- `scripts/make_logos.py` — draws the launcher logos (`src/assets/header.png` VHS name, `pad.png` cassette)

---

## Credits and licences

- Author: **alfchk**.
- Thanks to **sylverb** for [Game & Watch Retro-Go SD](https://github.com/sylverb/game-and-watch-retro-go-sd), the firmware
  and the core/homebrew template (MIT) this core is built on.
- Thanks to **julenvitoria** for [ScummVM for Game & Watch (Retro-Go SD)](https://github.com/julenvitoria/scummvm-retro-go-sd).
- Thanks to **Widge** for the Singe versions of Captain Power and Video Driver.
- Thanks to the **Hypseus Singe** project ([github.com/DirtBagXon/hypseus-singe](https://github.com/DirtBagXon/hypseus-singe))
  and its game data ([hypseus_singe_data](https://github.com/DirtBagXon/hypseus_singe_data)).
- Third-party code included: Lua 5.1 (MIT), stb_truetype (public domain), TLSF allocator by Matthew Conte (BSD).
- Hypseus Singe was used only as a **behaviour reference**; no code was copied from it.
- Games and videos belong to their respective owners and are not distributed here.

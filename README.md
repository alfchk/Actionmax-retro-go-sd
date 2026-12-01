# Action Max core for Game & Watch (retro-go SD)

Plays the 5 Action Max VHS light-gun games (Worlds of Wonder, 1987) on the
Game & Watch with the retro-go SD firmware. The D-pad replaces the light gun.

## Games

All 5 games have been tested on the console and work well:

- 38 Ambush Alley
- Blue Thunder
- Hydrosub 2021
- The Rescue of Pops Ghostly
- Sonic Fury

## Contents

| Path | What it is |
|---|---|
| `src/main.c` | the core (logos in `src/assets`) |
| `actionmax.bin` | ready-made core, copy it to `/cores/` on the SD card |
| `tools/actionmax_tool.py` | video converter (`python actionmax_tool.py --help`) |
| `tools/standalone/` | the standalone converter (the script + ffmpeg in one program), built by `.github/workflows/converter.yml` |

## 1. What you need

- The Action Max videos in the Daphne / Hypseus layout (for example the
  `actionmax` folder of hypseus_singe_data): one framefile per game
  (`38ambushalley.txt`, `bluethunder.txt`, `hydrosub2021.txt`,
  `popsghostly.txt`, `sonicfury.txt`) plus the `.m2v` videos and `.ogg`
  sound files listed in them.
- Either the standalone converter from the releases (nothing to install, see below),
  or Python 3 with ffmpeg and ffprobe in the PATH to run the script.

## 2. Converting the videos (required)

The original `.m2v`/`.ogg` files cannot be played as they are: the Game & Watch
is far too slow to decode MPEG-2. Each game must be converted once into a
single `.gwld` file.

### The easy way: the standalone converter

Each release has the converter as a single program, with everything it needs inside
(the same script and a small ffmpeg): no Python, no ffmpeg to install. Download the
one for your system:

| System | File |
|---|---|
| Windows (also Windows on ARM) | `actionmax-converter-windows-x64.exe` |
| macOS, Apple Silicon (M1 and later) | `actionmax-converter-macos-arm64` |
| macOS, Intel | `actionmax-converter-macos-x64` |
| Linux x64 (also Chromebooks in Linux mode) | `actionmax-converter-linux-x64` |
| Linux ARM64 (Raspberry Pi 4/5, ARM Chromebooks) | `actionmax-converter-linux-arm64` |

- **Windows:** drag the `actionmax` folder onto the `.exe`. Windows may warn that the
  program is unknown (it is not signed): click *More info*, then *Run anyway*.
- **macOS:** the first time, right-click the file and choose *Open* (it is not
  signed, so a double-click is refused). It opens in Terminal: drag the `actionmax`
  folder into the window and press Enter.
- **Linux:** make it executable (`chmod +x actionmax-converter-linux-*`), run it, then
  drag the `actionmax` folder into the terminal (or type its path) and press Enter.
  You can also give the folder on the command line.

The `.gwld` files are written to an `out` folder inside the `actionmax` folder. The
program converts exactly as the script below does, and gives the same files.

Give it the `actionmax` folder itself, the one with the games' `.txt` files, and keep it
as Hypseus has it: each `.txt` gives the path of its videos, sometimes in a subfolder.
For example, for 38 Ambush Alley:

```
actionmax/                        <- the folder to give the converter
|-- 38ambushalley.txt
|-- video_actionmaxintro.m2v
|-- video_actionmaxintro.ogg
`-- 38ambushalley/
    |-- video_38ambushalley.m2v
    `-- video_38ambushalley.ogg
```

A video that is not where its `.txt` says is skipped, and the converter warns about it
at the end: move it there, delete the incomplete `.gwld` from `out` and run it again.
If you give it a folder with no `.txt` file (a game's subfolder, for instance), it
tells you which folder to give instead.

**Android:** install [Termux](https://termux.dev) (from F-Droid), then in Termux:
`pkg install python ffmpeg`, `termux-setup-storage`, and run the script as below on
the folder in your phone's storage (e.g. `python actionmax_tool.py
~/storage/shared/actionmax`). It is much slower than on a computer.

The program contains ffmpeg (https://ffmpeg.org), built from its source
(`FFmpeg/FFmpeg`, the tag in the workflow) under the LGPL 2.1; its licence is
included in the program and the build script is `tools/standalone/build_ffmpeg.sh`.

### With Python and ffmpeg: the script

Put `actionmax_tool.py` in the `actionmax` folder and run:

```
python actionmax_tool.py
```

or point it at the folder:

```
python actionmax_tool.py path\to\actionmax
```

The `.gwld` files are written to the `out` folder, one per game, named after
the game (e.g. `out/Sonic Fury.gwld`). Games already in `out` are skipped;
delete a file to convert it again.

What the conversion does, for each game:

- reads the framefile and joins its clips in disc-frame order (the Action Max
  intro is kept, the Singe menu video `video_menu` is not);
- video: raw 525-line disc captures (height 520 or more) are deinterlaced and
  cropped to the 480 visible lines; everything is resampled to 24 frames per
  second and scaled to 320x240 (the Game & Watch screen);
- each frame is stored as a JPEG image (quality 6);
- sound: the `.ogg` with the same name as the clip (or the video's own
  soundtrack if there is none), mono, 22050 Hz, 16-bit, cut into one block per
  frame (919 samples) and stored next to its image;
- everything goes into one `.gwld` file (header + frame offset table +
  image/sound blocks), so the core reads one block per frame.

A game takes several minutes to convert and a few hundred MB on the SD card.

## 3. Installing on the SD card

| File | Destination |
|---|---|
| `actionmax.bin` | `/cores/` |
| `<game>.gwld` | `/roms/actionmax/` |

`.gwld` files made earlier with the laserdisc core's converter work as they
are: just move them to `/roms/actionmax/`.

## 4. Controls

| Button | Action |
|---|---|
| D-pad | move the crosshair (it speeds up when held) |
| A or B | fire |
| START | pause / resume |
| SELECT | hold 2 seconds to restart the tape |

As on the real Action Max, a shot only counts while the sensor light in the
bottom right of the picture is lit, and only if the crosshair is on the bright
target spot. The crosshair flashes green on a hit (with a beep) and red on a
miss. The top line shows hits, shots and accuracy (`TOUCHES` = hits,
`TIRS` = shots). At the end of the tape, hold SELECT 2 seconds to play again.

## 5. Building the core

With Docker:

```
docker run --rm -v "%cd%:/opt/workdir" -w /opt/workdir sylverb/retro-go-sd-builder:v1.5 make -j4 PROJECT_KIND=core
```

This produces `actionmax.bin`.

## 6. Releases

GitHub builds everything. `.github/workflows/build.yml` builds `actionmax.bin` on every
push and pull request. To publish a version, push a tag:

```
git tag v1.0.1
git push origin v1.0.1
```

and the release of that tag is created with `actionmax.bin` and the 5 standalone
converters attached (`.github/workflows/converter.yml` builds and checks them first).

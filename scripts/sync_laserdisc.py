"""sync_laserdisc.py - copies the Singe engine of the laserdisc core into src/ld/.

The Action Max core plays Captain Power and Video Driver (Singe games: the tape video plus a
Lua script) with the Singe engine of the laserdisc core
(https://github.com/alfchk/Laserdisc-retro-go-sd). This script copies it here:

    src/ld/ld_main.c     <- laserdisc src/main.c (entry renamed ld_app_main, JPEG buffers shared)
    src/ld/singe/        <- laserdisc src/singe/ (Singe engine, Lua 5.1, TLSF, stb_truetype)
    src/ld/gw_rom.h      <- laserdisc src/rom/gw_rom.h (arcade boards are NOT included:
                            src/ld/rom_stub.c answers "not supported")

USAGE
    python scripts/sync_laserdisc.py [path/to/laserdisc-core]
"""
import os, shutil, sys

here = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
src = sys.argv[1] if len(sys.argv) > 1 else os.path.join(here, "..", "..", "gw-laserdisc", "laserdisc-core")
src = os.path.join(os.path.abspath(src), "src")
dst = os.path.join(here, "src", "ld")
os.makedirs(dst, exist_ok=True)

t = open(os.path.join(src, "main.c"), encoding="utf-8").read()
for a, b in [
    ("static uint8_t jpg_in[JPG_MAX]", "uint8_t jpg_in[JPG_MAX]"),
    ("static uint8_t jpeg_work[JPEG_WORK_SIZE]", "uint8_t jpeg_work[JPEG_WORK_SIZE]"),
    ("void app_main(uint8_t load_state", "void ld_app_main(uint8_t load_state"),
]:
    assert t.count(a) == 1, a
    t = t.replace(a, b)
t = ("/* COPY of laserdisc-core/src/main.c made by scripts/sync_laserdisc.py - do not edit here. */\n" + t)
open(os.path.join(dst, "ld_main.c"), "w", encoding="utf-8", newline="\n").write(t)

shutil.rmtree(os.path.join(dst, "singe"), ignore_errors=True)
shutil.copytree(os.path.join(src, "singe"), os.path.join(dst, "singe"))
shutil.copy2(os.path.join(src, "rom", "gw_rom.h"), os.path.join(dst, "gw_rom.h"))
print("ok:", dst)

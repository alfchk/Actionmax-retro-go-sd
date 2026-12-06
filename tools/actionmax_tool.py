"""
actionmax_tool.py - video converter for the Game & Watch Action Max core.

Converts, and only converts, the games of the Action Max core:
  - the 5 Action Max tapes (Worlds of Wonder, 1987):
        38 Ambush Alley, Blue Thunder, Hydrosub 2021,
        The Rescue of Pops Ghostly, Sonic Fury
  - Captain Power and the Soldiers of the Future (Mattel, 1987): the 5 tapes
        (cpower1-4, cpowergh), Singe 2 versions by Widge
  - Video Driver (View-Master, 1988): the 6 tapes
        (calichase, halahara, patrolman, pursuit, roadracer, seaside), Singe 2 versions by Widge

USAGE
    python actionmax_tool.py [folder]

    folder : the "actionmax" folder (Daphne / Hypseus / hypseus_singe_data
             layout). Default: the current folder.

    It reads, in that folder, each game's framefile (38ambushalley.txt,
    bluethunder.txt, ...) and the .m2v videos and .ogg sounds it lists,
    and writes one file per game in the "out" folder:

        out/38 Ambush Alley.gwld
        out/Blue Thunder.gwld
        out/Hydrosub 2021.gwld
        out/The Rescue of Pops Ghostly.gwld
        out/Sonic Fury.gwld

    The Action Max intro is kept, the Singe menu video (video_menu.m2v) is not.

    Captain Power / Video Driver: the folder (or one of its sub-folders) must hold the
    game as distributed for Hypseus Singe: the framefiles (cpower1.txt ... / calichase.txt ...),
    the video folder and the scripts (captainpower.zip / videodriver.zip, or unzipped).
    Each tape gives 4 files in "out":
        <title>.gwld (video)  <title>.gwli (index)  <title>.gwlp (Singe pack)  <title>.txt (id)
    This part uses gwld_tool.py, luabc.py and luac_gw.exe (from the laserdisc core),
    which must be next to actionmax_tool.py.

    Existing files in "out" are skipped (delete them to convert again).

    Copy everything from "out" to /roms/actionmax/ on the SD card.

REQUIREMENTS
    Python 3, ffmpeg and ffprobe in the PATH.
    Captain Power / Video Driver: also numpy and Pillow (pip install numpy pillow).
"""
import os, shutil, struct, subprocess, sys

OUT_DIR = "out"
TMP_DIR = os.path.join(OUT_DIR, "_temp")
OUT_FPS = 24
SR = 22050
SMP = 919                      # audio samples per frame (22050 / 24)
VIDEO_EXT = (".m2v", ".mpg", ".mpeg", ".mp4", ".mkv", ".ogv", ".avi", ".m4v", ".mov")
GAMES = [   # framefile name (without .txt), output name
    ("38ambushalley", "38 Ambush Alley"),
    ("bluethunder", "Blue Thunder"),
    ("hydrosub2021", "Hydrosub 2021"),
    ("popsghostly", "The Rescue of Pops Ghostly"),
    ("sonicfury", "Sonic Fury"),
]
SKIP_CLIPS = ("video_menu",)
SINGE_TAPES = {   # framefile name (without .txt) of the Singe games (Captain Power, Video Driver)
    "cpower1", "cpower2", "cpower3", "cpower4", "cpowergh",
    "calichase", "halahara", "patrolman", "pursuit", "roadracer", "seaside",
}


def find_file(d, name):
    """File in folder d, ignoring upper/lower case."""
    p = os.path.normpath(os.path.join(d, name.replace("\\", "/")))
    if os.path.isfile(p):
        return p
    folder, base = os.path.split(p)
    try:
        for f in os.listdir(folder):
            if f.lower() == base.lower():
                return os.path.join(folder, f)
    except OSError:
        pass
    return None


def read_framefile(path):
    """Framefile -> sorted list of (disc frame, video path); missing videos are reported."""
    base = os.path.dirname(path)
    lines = [l.strip() for l in open(path, encoding="utf-8", errors="ignore") if l.strip()]
    if not lines:
        return [], []
    first = lines[0].split(None, 1)
    if len(first) == 2 and first[0].lstrip("-").isdigit():
        vdir, entries = base, lines
    else:
        vdir, entries = os.path.join(base, lines[0].replace("\\", "/")), lines[1:]
    clips, missing = [], []
    for l in entries:
        parts = l.split(None, 1)
        if len(parts) != 2 or not parts[0].lstrip("-").isdigit():
            continue
        name = parts[1].strip()
        if not name.lower().endswith(VIDEO_EXT):
            continue
        if os.path.splitext(os.path.basename(name))[0].lower() in SKIP_CLIPS:
            continue
        vp = find_file(vdir, name) or find_file(base, name)
        if vp:
            clips.append((int(parts[0]), vp))
        else:
            missing.append(name)
    clips.sort()
    return clips, missing


def video_filter(vp):
    r = subprocess.run(("ffprobe", "-v", "error", "-select_streams", "v:0", "-show_entries",
                        "stream=width,height", "-of", "csv=p=0", vp), capture_output=True, text=True)
    try:
        w, h = (int(x) for x in r.stdout.strip().split(",")[:2])
    except ValueError:
        w, h = 0, 0
    pre = f"yadif=0,crop={w}:480:0:44," if h >= 520 else ""     # raw 525-line disc capture
    return f"{pre}fps={OUT_FPS},scale=320:240:flags=lanczos"


def clear_dir(d):
    os.makedirs(d, exist_ok=True)
    for f in os.listdir(d):
        os.remove(os.path.join(d, f))


def clip_audio(vp, nframes):
    """Sound of a clip: the .ogg with the same name, else the video's own audio track."""
    need = nframes * SMP * 2
    raw = os.path.join(TMP_DIR, "audio.raw")
    if os.path.exists(raw):
        os.remove(raw)
    ogg = os.path.splitext(vp)[0] + ".ogg"
    src, extra = (ogg, ()) if os.path.isfile(ogg) else (vp, ("-vn",))
    subprocess.run(("ffmpeg", "-loglevel", "quiet", "-y", "-i", src) + extra +
                   ("-f", "s16le", "-acodec", "pcm_s16le", "-ac", "1", "-ar", str(SR), raw))
    pcm = open(raw, "rb").read() if os.path.exists(raw) else b""
    if not pcm:
        print(f"      no sound found for {os.path.basename(vp)} (silent clip)")
    return pcm[:need] + b"\x00" * max(0, need - len(pcm))


def convert(clips, out_path):
    frames_dir = os.path.join(TMP_DIR, "frames")
    clip_dir = os.path.join(TMP_DIR, "clip")
    clear_dir(frames_dir)
    pcm_all = bytearray()
    n = 0
    for _, vp in clips:
        clear_dir(clip_dir)
        subprocess.run(("ffmpeg", "-hide_banner", "-loglevel", "error", "-y", "-i", vp,
                        "-vf", video_filter(vp), "-pix_fmt", "yuvj420p", "-q:v", "6",
                        os.path.join(clip_dir, "c_%06d.jpg")))
        cf = sorted(os.listdir(clip_dir))
        if not cf:
            raise RuntimeError(f"ffmpeg could not read any frame of {os.path.basename(vp)}")
        pcm_all.extend(clip_audio(vp, len(cf)))
        for f in cf:
            n += 1
            os.replace(os.path.join(clip_dir, f), os.path.join(frames_dir, f"f_{n:06d}.jpg"))
        print(f"   {len(cf):>6} frames  {os.path.basename(vp)}")
    frs = sorted(os.listdir(frames_dir))
    nf, bpf = len(frs), SMP * 2
    tmp = out_path + ".tmp"
    with open(tmp, "wb") as out:
        out.write(struct.pack("<4sIIi", b"GWLD", 1, nf, 0))     # .gwld v1 header
        out.write(b"\x00" * (nf * 4))                            # frame offset table
        offs = []
        for i, fn in enumerate(frs):
            offs.append(out.tell())
            jpg = open(os.path.join(frames_dir, fn), "rb").read()
            out.write(struct.pack("<I", len(jpg)))
            out.write(jpg)
            out.write(bytes(pcm_all[i * bpf:(i + 1) * bpf]))
        out.seek(16)
        out.write(struct.pack(f"<{nf}I", *offs))
    os.replace(tmp, out_path)
    return nf


def tape_title(d, fn, game):
    """'Captain Power (Skill 1) Future Force Training', 'Video Driver - California Chase':
    the tape title is the singeSetGameName of its script (<framefile>.singe)."""
    import re
    stem = os.path.splitext(fn)[0]
    sub = stem
    for r, _, fs in os.walk(d):
        sp = next((os.path.join(r, f) for f in fs if f.lower() == stem.lower() + ".singe"), None)
        if sp:
            m = re.search(rb'^\s*singeSetGameName\(\s*"([^"]+)"', open(sp, "rb").read(), re.M)
            if m:
                name = m.group(1).decode("latin1").strip()
                sub = name.split(":", 1)[1].strip() if ":" in name else name
            break
    sub = re.sub(r'[<>:"/\|?*]', "", sub).strip() or stem
    m = re.fullmatch(r"cpower(\d)", stem.lower())
    if m:
        return f"{game} (Skill {m.group(1)}) {sub}"
    return f"{game} - {sub}"


def convert_singe(src):
    """Captain Power / Video Driver: video + index + Singe pack, made by gwld_tool.py."""
    found = []
    for r, ds, fs in os.walk(src):
        ds[:] = [d for d in ds if d != OUT_DIR and not d.startswith("_")]
        for fn in sorted(fs):
            if fn.lower().endswith(".txt") and os.path.splitext(fn)[0].lower() in SINGE_TAPES:
                found.append((r, fn))
    if not found:
        return 0
    here = os.path.dirname(os.path.abspath(__file__))
    if here not in sys.path:
        sys.path.insert(0, here)
    try:
        import gwld_tool as gt
    except ImportError:
        print("Captain Power / Video Driver: gwld_tool.py (and luabc.py, luac_gw.exe) must be next to "
              "actionmax_tool.py")
        return 0
    out = os.path.abspath(OUT_DIR)
    gt.OUT_DIR = out
    # the game is known from the framefile name, whatever the folder is called
    ident = gt.identify
    def identify(path):
        stem = os.path.splitext(os.path.basename(path))[0].lower()
        if stem in SINGE_TAPES:
            return ("captainpower", "Captain Power") if stem.startswith("cpower") else ("videodriver", "Video Driver")
        return ident(path)
    gt.identify = identify
    rep = gt.Report()
    done = 0
    for r, fn in found:
        p = os.path.join(r, fn)
        missing = []
        cs = gt.parse_ff(p, missing)
        gid, tit = gt.identify(p)
        if gid not in ("captainpower", "videodriver"):
            continue
        if not cs:
            print(f"{fn}: video(s) not found: " + ", ".join(os.path.basename(m) for m in missing[:4]))
            continue
        vids = frozenset(os.path.normcase(os.path.abspath(vp)) for _, vp in cs)
        gt.local_singe_entry([vp for _, vp in cs])      # unzips the scripts: the tape title is in them
        tit = tape_title(r, fn, tit)
        g = rep.game(tit, gid, f"framefile {p}")
        if os.path.exists(os.path.join(out, tit + ".gwld")) and os.path.exists(os.path.join(out, tit + ".gwlp")):
            print(f"{tit}: already in {OUT_DIR}, skipped")
            continue
        print(f"{tit}: {len(cs)} clip(s)")
        gt.convert_game(cs, gid, tit, g)
        if g["status"] == "error":
            print(f"   FAILED: " + "; ".join(g.get("notes", [])[-2:]))
            continue
        if gt.auto_singe_pack(gid, tit, os.path.splitext(fn)[0], cs, g, out_dir=out):
            done += 1
        else:
            print(f"   {tit}: Singe pack NOT made (scripts not found next to the video?): "
                  "the tape would only play as a film")
    return done


def main():
    if "-h" in sys.argv or "--help" in sys.argv:
        print(__doc__)
        return
    for tool in ("ffmpeg", "ffprobe"):
        if not shutil.which(tool):
            print(f"ERROR: {tool} not found. Install ffmpeg and add it to the PATH.")
            return
    src = next((a for a in sys.argv[1:] if not a.startswith("-")), ".")
    if not os.path.isdir(src):
        print(f"ERROR: folder not found: {src}")
        return
    os.makedirs(OUT_DIR, exist_ok=True)
    done = 0
    for gid, title in GAMES:
        ff = find_file(src, gid + ".txt")
        out_path = os.path.join(OUT_DIR, title + ".gwld")
        if not ff:
            continue
        if os.path.exists(out_path):
            print(f"{title}: already in {OUT_DIR}, skipped")
            continue
        clips, missing = read_framefile(ff)
        for m in missing:
            print(f"{title}: video listed in {gid}.txt but not found: {m}")
        if not clips:
            print(f"{title}: no video to convert")
            continue
        print(f"{title}: {len(clips)} clip(s)")
        try:
            nf = convert(clips, out_path)
            print(f"   OK: {nf} frames ({nf / OUT_FPS / 60:.1f} min) -> {out_path}")
            done += 1
        except Exception as e:
            print(f"   FAILED: {e}")
        finally:
            shutil.rmtree(TMP_DIR, ignore_errors=True)
    done += convert_singe(src)
    if not done:
        print("Nothing converted: no Action Max framefile (38ambushalley.txt, ...), Captain Power "
              "(cpower1.txt, ...) or Video Driver (calichase.txt, ...) found in " + os.path.abspath(src))
    print(f"\n{done} game(s) converted. Copy the files from \"{OUT_DIR}\" to /roms/actionmax/ on the SD card.")


if __name__ == "__main__":
    try:
        main()
    finally:
        if os.name == "nt" and sys.stdin and sys.stdin.isatty():
            try:
                input("\nPress Enter to close...")
            except EOFError:
                pass

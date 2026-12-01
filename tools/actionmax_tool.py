"""
actionmax_tool.py - video converter for the Game & Watch Action Max core.

Converts the 5 Action Max tapes (Worlds of Wonder, 1987):
    38 Ambush Alley, Blue Thunder, Hydrosub 2021,
    The Rescue of Pops Ghostly, Sonic Fury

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
    Existing files in "out" are skipped (delete them to convert again).

    Copy the .gwld files to /roms/actionmax/ on the SD card.

REQUIREMENTS
    Python 3, ffmpeg and ffprobe in the PATH.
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


def find_file(d, name):
    """File in folder d, ignoring upper/lower case."""
    p = os.path.normpath(os.path.join(d, name.replace("\\", "/")))
    if os.path.isfile(p):
        return p
    folder, base = os.path.split(p)
    try:
        for f in os.listdir(folder or "."):   # ("" when the file is in the current folder)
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
            print(f"{title}: {gid}.txt not found in {os.path.abspath(src)}")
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
    print(f"\n{done} game(s) converted. Copy the .gwld files from \"{OUT_DIR}\" to /roms/actionmax/ on the SD card.")


if __name__ == "__main__":
    try:
        main()
    finally:
        if os.name == "nt" and sys.stdin and sys.stdin.isatty():
            try:
                input("\nPress Enter to close...")
            except EOFError:
                pass

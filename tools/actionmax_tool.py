"""
actionmax_tool.py : outil du core Action Max (Game & Watch retro-go SD).

Les 5 cassettes Action Max (Worlds of Wonder, 1987) :
    38 Ambush Alley, Blue Thunder, Hydrosub 2021, The Rescue of Pops Ghostly, Sonic Fury

1) CONVERSION (par defaut) :
       python actionmax_tool.py                 (ou double-clic sur convertir.bat)
       python actionmax_tool.py D:\\mes\\videos   (dossier a fouiller en plus)
   - cherche les framefiles des 5 jeux (38ambushalley.txt...) et leurs videos
     (dossier "actionmax" du depot hypseus_singe_data / DaphneX / Hypseus),
     dans le dossier courant, C:\\gw-actionmax, C:\\gw-laserdisc, le Bureau...
   - si pas de framefile : prend directement video_<jeu>.m2v / .mp4 s'il existe
   - garde l'intro Action Max + la cassette du jeu (pas la video du menu Singe)
   - ecrit actionmax_output\\<Titre>.gwld (320x240, 24 i/s, son 22 kHz)
   - a la fin, propose de les copier sur la carte SD (J:\\roms\\actionmax)
   Les .gwld deja faits pour le core laserdisc marchent tels quels :
   il suffit de les deplacer dans J:\\roms\\actionmax.

2) JAQUETTES :
       python actionmax_tool.py --covers J:\\roms\\actionmax
   une image .png/.jpg du meme nom que le .gwld -> J:\\covers\\actionmax\\<jeu>.img

3) REPARER un .gwld (images refusees par la console, ecran bleu) :
       python actionmax_tool.py --fix J:\\roms\\actionmax

4) EXTRAIRE un morceau en .mp4 pour le regarder sur PC :
       python actionmax_tool.py --extract "J:\\roms\\actionmax\\Sonic Fury.gwld" 60 30

Depend de : Python 3, ffmpeg et ffprobe dans le PATH (Pillow conseille).
"""
import os, re, shutil, struct, subprocess, sys

OUT_DIR = "actionmax_output"
TMP_DIR = os.path.join(OUT_DIR, "_temp")
OUT_FPS = 24
SR = 22050
SMP = 919                      # echantillons par image (22050 / 24)
VIDEO_EXT = (".m2v", ".mpg", ".mpeg", ".mp4", ".mkv", ".ogv", ".avi", ".m4v", ".mov")
IMG_EXT = (".png", ".jpg", ".jpeg", ".bmp", ".gif", ".webp")
SD_ROMS = r"J:\roms\actionmax"
SD_COVERS = r"J:\covers\actionmax"

GAMES = [   # identifiant, titre (nom du .gwld)
    ("38ambushalley", "38 Ambush Alley"),
    ("bluethunder", "Blue Thunder"),
    ("hydrosub2021", "Hydrosub 2021"),
    ("popsghostly", "The Rescue of Pops Ghostly"),
    ("sonicfury", "Sonic Fury"),
]
SKIP_CLIPS = ("video_menu",)   # menu du jeu Singe : inutile sur la console

SKIP_DIRS = {OUT_DIR.lower(), ".git", "node_modules", "appdata", "windows", "$recycle.bin",
             "program files", "program files (x86)", "programdata", "_temp", "gwld_output"}


def pause():
    if os.name == "nt" and "--yes" not in sys.argv:
        try:
            input("\nAppuie sur Entree pour fermer...")
        except EOFError:
            pass


def ask(q):
    if "--yes" in sys.argv:
        return True
    try:
        return input(q + " (o/n) ").strip().lower().startswith(("o", "y"))
    except EOFError:
        return False


# ---------------------------------------------------------------------------
# Recherche des sources
# ---------------------------------------------------------------------------
def search_roots():
    here = os.path.dirname(os.path.abspath(__file__))
    roots = [a for a in sys.argv[1:] if not a.startswith("--") and os.path.isdir(a)]
    roots += [os.getcwd(), here, os.path.dirname(here), r"C:\gw-actionmax", r"C:\gw-laserdisc"]
    home = os.path.expanduser("~")
    for d in ("Desktop", "Bureau", "Documents", "Downloads", "Videos"):
        roots.append(os.path.join(home, d))
    out, seen = [], set()
    for r in roots:
        r = os.path.normcase(os.path.abspath(r))
        if os.path.isdir(r) and r not in seen:
            seen.add(r)
            out.append(r)
    return out


def walk(roots, max_files=80000):
    """(nom de fichier en minuscules -> [chemins]) pour les .txt et videos."""
    idx, n = {}, 0
    for r in roots:
        for d, dirs, files in os.walk(r):
            dirs[:] = [x for x in dirs if x.lower() not in SKIP_DIRS and not x.startswith(".")]
            for f in files:
                low = f.lower()
                if low.endswith(".txt") or low.endswith(VIDEO_EXT):
                    idx.setdefault(low, []).append(os.path.join(d, f))
                n += 1
                if n > max_files:
                    return idx
    return idx


def find_file(d, name):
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


def parse_framefile(p):
    """framefile Daphne/Singe -> [(image, video)] (videos introuvables ignorees)."""
    bd = os.path.dirname(p)
    try:
        ls = [l.strip() for l in open(p, encoding="utf-8", errors="ignore") if l.strip()]
    except OSError:
        return []
    if not ls:
        return []
    first = ls[0].split(None, 1)
    if len(first) == 2 and first[0].lstrip("-").isdigit():
        sd, es = bd, ls
    else:
        rel = ls[0].replace("\\", "/")
        sd = next((c for c in (os.path.join(bd, rel), bd) if os.path.isdir(c)), bd)
        es = ls[1:]
    cs = []
    for l in es:
        ps = l.split(None, 1)
        if len(ps) == 2 and ps[0].lstrip("-").isdigit() and ps[1].strip().lower().endswith(VIDEO_EXT):
            vp = find_file(sd, ps[1].strip())
            if vp:
                cs.append((int(ps[0]), vp))
    cs.sort()
    return cs


def find_sources(idx, gid):
    """Clips a convertir pour un jeu : [(image, video)], ou []."""
    best = []
    for p in idx.get(gid + ".txt", []):
        cs = parse_framefile(p)
        cs = [(d, v) for d, v in cs if not os.path.splitext(os.path.basename(v))[0].lower() in SKIP_CLIPS]
        if any(gid in os.path.basename(v).lower() for _, v in cs) and len(cs) > len(best):
            best = cs
    if best:
        return best
    for ext in VIDEO_EXT:                        # pas de framefile : la video du jeu seule
        for name in ("video_" + gid + ext, gid + ext):
            if name in idx:
                return [(0, idx[name][0])]
    return []


# ---------------------------------------------------------------------------
# Conversion
# ---------------------------------------------------------------------------
def video_size(vp):
    r = subprocess.run(("ffprobe", "-v", "error", "-select_streams", "v:0", "-show_entries",
                        "stream=width,height", "-of", "csv=p=0", vp), capture_output=True, text=True)
    try:
        w, h = r.stdout.strip().split(",")[:2]
        return int(w), int(h)
    except Exception:
        return 0, 0


def video_filter(vp):
    w, h = video_size(vp)
    pre = f"yadif=0,crop={w}:480:0:44," if h >= 520 else ""
    return f"{pre}fps={OUT_FPS},scale=320:240:flags=lanczos"


def clear_dir(d):
    os.makedirs(d, exist_ok=True)
    for f in os.listdir(d):
        os.remove(os.path.join(d, f))


def clip_audio(vp, nframes, notes):
    """Son du clip : .ogg du meme nom (Daphne/Singe), sinon la piste de la video."""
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
        notes.append(f"{os.path.basename(vp)} : pas de son trouve (clip muet)")
    return pcm[:need] + b"\x00" * max(0, need - len(pcm))


def convert(gid, title, clips, out_path):
    frames_dir = os.path.join(TMP_DIR, "frames")
    clip_dir = os.path.join(TMP_DIR, "clip")
    clear_dir(frames_dir)
    pcm_all = bytearray()
    notes, n = [], 0
    for _, vp in clips:
        clear_dir(clip_dir)
        subprocess.run(("ffmpeg", "-hide_banner", "-loglevel", "error", "-y", "-i", vp,
                        "-vf", video_filter(vp), "-pix_fmt", "yuvj420p", "-q:v", "6",
                        os.path.join(clip_dir, "c_%06d.jpg")))
        cf = sorted(os.listdir(clip_dir))
        if not cf:
            raise RuntimeError(f"ffmpeg n'a pu lire aucune image de {os.path.basename(vp)}")
        pcm_all.extend(clip_audio(vp, len(cf), notes))
        for f in cf:
            n += 1
            os.replace(os.path.join(clip_dir, f), os.path.join(frames_dir, f"f_{n:06d}.jpg"))
        print(f"   {len(cf):>6} images  {os.path.basename(vp)}")
    frs = sorted(os.listdir(frames_dir))
    nf, bpf = len(frs), SMP * 2
    tmp = out_path + ".tmp"
    with open(tmp, "wb") as out:
        out.write(struct.pack("<4sIIi", b"GWLD", 1, nf, 0))
        out.write(b"\x00" * (nf * 4))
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
    return nf, notes


def run_convert():
    for tool in ("ffmpeg", "ffprobe"):
        if not shutil.which(tool):
            print(f"ERREUR : {tool} introuvable. Installe ffmpeg et ajoute-le au PATH.")
            return
    roots = search_roots()
    print("Recherche des videos Action Max dans :")
    for r in roots:
        print("   " + r)
    idx = walk(roots)
    os.makedirs(OUT_DIR, exist_ok=True)
    done, missing = [], []
    for gid, title in GAMES:
        out_path = os.path.join(OUT_DIR, title + ".gwld")
        if os.path.exists(out_path) and "--force" not in sys.argv:
            print(f"\n{title} : deja fait ({out_path})")
            done.append(out_path)
            continue
        clips = find_sources(idx, gid)
        if not clips:
            missing.append(title)
            continue
        print(f"\n{title} [{gid}] : {len(clips)} clip(s)")
        try:
            nf, notes = convert(gid, title, clips, out_path)
            print(f"   OK : {nf} images ({nf / OUT_FPS / 60:.1f} min)")
            for x in notes:
                print("   note : " + x)
            done.append(out_path)
        except Exception as e:
            print(f"   ECHEC : {e}")
        finally:
            shutil.rmtree(TMP_DIR, ignore_errors=True)
    print()
    if missing:
        print("Videos introuvables pour : " + ", ".join(missing))
        print("(dossier 'actionmax' de hypseus_singe_data avec ses videos .m2v/.ogg ;")
        print(" donne son emplacement : python actionmax_tool.py D:\\chemin\\vers\\actionmax)")
    if done and os.path.isdir(os.path.dirname(SD_ROMS)):
        if ask(f"Copier {len(done)} jeu(x) sur la carte SD ({SD_ROMS}) ?"):
            os.makedirs(SD_ROMS, exist_ok=True)
            for p in done:
                print("   copie " + os.path.basename(p))
                shutil.copy2(p, os.path.join(SD_ROMS, os.path.basename(p)))
            print("OK")


# ---------------------------------------------------------------------------
# Jaquettes
# ---------------------------------------------------------------------------
def _norm(s):
    return re.sub(r"[^a-z0-9]", "", s.lower())


def image_to_cover(src, out):
    try:
        from PIL import Image
        im = Image.open(src)
        if im.mode in ("RGBA", "LA", "P"):
            im = im.convert("RGBA")
            bg = Image.new("RGB", im.size, (0, 0, 0))
            bg.paste(im, mask=im.split()[-1])
            im = bg
        im = im.convert("RGB")
        im.thumbnail((186, 100), Image.LANCZOS)
        im.save(out, "JPEG", quality=90, optimize=True, progressive=False, subsampling=2)
        return True
    except ImportError:
        pass
    except Exception:
        return False
    r = subprocess.run(("ffmpeg", "-loglevel", "error", "-y", "-i", src, "-vf",
                        "scale=186:100:force_original_aspect_ratio=decrease:flags=lanczos",
                        "-pix_fmt", "yuvj420p", "-q:v", "2", "-frames:v", "1", "-f", "mjpeg", out))
    return r.returncode == 0 and os.path.exists(out)


def make_covers(roms_dir, covers_dir):
    os.makedirs(covers_dir, exist_ok=True)
    files = sorted(os.listdir(roms_dir))
    names = {_norm(t): gid for gid, t in GAMES}
    n = 0
    for fn in files:
        if not fn.lower().endswith(".gwld"):
            continue
        stem = os.path.splitext(fn)[0]
        keys = {_norm(stem)}
        if _norm(stem) in names:
            keys.add(_norm(names[_norm(stem)]))
        img = next((os.path.join(roms_dir, f) for f in files
                    if os.path.splitext(f)[1].lower() in IMG_EXT and _norm(os.path.splitext(f)[0]) in keys), None)
        if not img:
            print(f"{stem} : pas d'image (mets {stem}.png a cote du .gwld)")
            continue
        if image_to_cover(img, os.path.join(covers_dir, stem + ".img")):
            n += 1
            print(f"{stem} : jaquette faite depuis {os.path.basename(img)}")
    print(f"\n{n} jaquette(s) dans {covers_dir}")


# ---------------------------------------------------------------------------
# Reparer / extraire
# ---------------------------------------------------------------------------
def jpeg_info(j):
    i = 2
    while i + 4 <= len(j):
        if j[i] != 0xFF:
            return None
        m = j[i + 1]
        if m == 0xFF:
            i += 1
            continue
        ln = (j[i + 2] << 8) | j[i + 3]
        if m in (0xC0, 0xC1, 0xC2):
            h = (j[i + 5] << 8) | j[i + 6]
            w = (j[i + 7] << 8) | j[i + 8]
            nc = j[i + 9]
            return w, h, tuple(j[i + 11 + 3 * c] for c in range(nc)), m == 0xC2
        if m == 0xDA:
            return None
        i += 2 + ln
    return None


def jpeg_ok(j):
    inf = jpeg_info(j)
    return bool(inf) and inf[0] <= 320 and inf[1] <= 240 and inf[2] == (0x22, 0x11, 0x11) and not inf[3]


def refit(j):
    """Recompresse une image en 320x240 4:2:0 baseline (Pillow, sinon ffmpeg)."""
    try:
        from PIL import Image
        import io
        im = Image.open(io.BytesIO(j)).convert("RGB")
        if im.height >= 520:
            top = (im.height - 480) // 2
            im = im.crop((0, top, im.width, top + 480))
        im = im.resize((320, 240), Image.LANCZOS)
        b = io.BytesIO()
        im.save(b, "JPEG", quality=85, subsampling=2, progressive=False)
        return b.getvalue()
    except ImportError:
        r = subprocess.run(("ffmpeg", "-v", "error", "-f", "mjpeg", "-i", "-", "-vf", "scale=320:240",
                            "-pix_fmt", "yuvj420p", "-q:v", "3", "-f", "mjpeg", "-"), input=j, capture_output=True)
        return r.stdout


def read_table(f):
    head = f.read(16)
    magic, ver, nf, f3 = struct.unpack("<4sIIi", head)
    if magic != b"GWLD":
        raise SystemExit("pas un fichier .gwld")
    if ver in (1, 3):
        fps, tpos = (23.976 if ver == 3 else 24.0), 16
    elif ver == 2:
        fps_m, _ = struct.unpack("<II", f.read(8))
        fps, tpos = (fps_m or 24000) / 1000.0, 24 + f3 * 16
    else:
        raise SystemExit(f"version {ver} inconnue")
    f.seek(tpos)
    return ver, nf, fps, tpos, list(struct.unpack(f"<{nf}I", f.read(nf * 4)))


def fix_gwld(path):
    with open(path, "rb") as f:
        ver, nf, fps, tpos, offs = read_table(f)
        f.seek(0)
        prefix = f.read(tpos)
        uniq = sorted(set(offs))
        bad = 0
        for o in uniq:
            f.seek(o)
            (n,) = struct.unpack("<I", f.read(4))
            bad += not jpeg_ok(f.read(n))
        if not bad:
            return "OK, rien a faire"
        tmp = path + ".fix.tmp"
        newpos = {}
        with open(tmp, "wb") as out:
            out.write(prefix)
            out.write(b"\0" * (nf * 4))
            for k, o in enumerate(uniq):
                f.seek(o)
                (n,) = struct.unpack("<I", f.read(4))
                j = f.read(n)
                pcm = f.read(SMP * 2)
                if not jpeg_ok(j):
                    j = refit(j)
                newpos[o] = out.tell()
                out.write(struct.pack("<I", len(j)))
                out.write(j)
                out.write(pcm)
                if k % 500 == 0:
                    print(f"\r   {k}/{len(uniq)}", end="", flush=True)
            print()
            out.seek(tpos)
            out.write(struct.pack(f"<{nf}I", *(newpos[o] for o in offs)))
    os.replace(tmp, path)
    return f"repare ({bad} images recompressees)"


def extract_gwld(path, start_s=0.0, dur_s=120.0):
    import tempfile
    with open(path, "rb") as f:
        ver, nf, fps, tpos, offs = read_table(f)
        a = max(0, int(start_s * fps))
        b = min(nf, a + int(dur_s * fps))
        if a >= b:
            raise SystemExit(f"debut au-dela de la fin (la video dure {nf / fps:.0f} s)")
        os.makedirs(OUT_DIR, exist_ok=True)
        base = os.path.splitext(os.path.basename(path))[0]
        out = os.path.join(OUT_DIR, f"{base}_extrait_{int(start_s)}s.mp4")
        tj = os.path.join(tempfile.gettempdir(), "amx_extract.mjpeg")
        ta = os.path.join(tempfile.gettempdir(), "amx_extract.raw")
        with open(tj, "wb") as vj, open(ta, "wb") as wa:
            for i in range(a, b):
                f.seek(offs[i])
                (n,) = struct.unpack("<I", f.read(4))
                vj.write(f.read(n))
                wa.write(f.read(SMP * 2))
    r = subprocess.run(("ffmpeg", "-v", "error", "-y", "-f", "mjpeg", "-framerate", f"{fps:g}", "-i", tj,
                        "-f", "s16le", "-ar", str(SR), "-ac", "1", "-i", ta,
                        "-c:v", "libx264", "-crf", "18", "-pix_fmt", "yuv420p", "-c:a", "aac", "-shortest", out))
    for x in (tj, ta):
        try:
            os.remove(x)
        except OSError:
            pass
    if r.returncode:
        raise SystemExit("ffmpeg a echoue")
    print("OK :", os.path.abspath(out))


# ---------------------------------------------------------------------------
if __name__ == "__main__":
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    try:
        if "-h" in sys.argv or "--help" in sys.argv:
            print(__doc__)
        elif "--covers" in sys.argv:
            rd = args[0] if args else SD_ROMS
            make_covers(rd, args[1] if len(args) > 1 else SD_COVERS)
        elif "--fix" in sys.argv:
            t = args[0] if args else SD_ROMS
            files = [t] if os.path.isfile(t) else sorted(
                os.path.join(t, x) for x in os.listdir(t) if x.lower().endswith(".gwld"))
            for p in files:
                print(os.path.basename(p))
                print("   " + fix_gwld(p))
        elif "--extract" in sys.argv:
            if not args:
                raise SystemExit("usage : --extract fichier.gwld [debut_s] [duree_s]")
            extract_gwld(args[0], float(args[1]) if len(args) > 1 else 0.0,
                         float(args[2]) if len(args) > 2 else 120.0)
        else:
            run_convert()
    finally:
        pause()

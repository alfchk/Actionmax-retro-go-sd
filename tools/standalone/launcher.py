"""Standalone Action Max converter: actionmax_tool.py with its own ffmpeg.

Built by .github/workflows/converter.yml (PyInstaller, one file per system) with a
small ffmpeg and ffprobe inside (tools/standalone/build_ffmpeg.sh). It runs
actionmax_tool.py unchanged; all it adds is:

  - the bundled ffmpeg/ffprobe first in the PATH, so the script finds them;
  - the actionmax folder: from the command line, from a folder dropped on the program
    (Windows), or asked for when started without one (drag it into the window);
  - it works inside that folder, so the .gwld files land in <actionmax folder>/out,
    and keeps the window open at the end when started by double-click.
"""
import os
import sys

# (run from source: the script is in tools/, one level up; PyInstaller bundles it)
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import actionmax_tool  # noqa: E402


def bundle_dir():
    # PyInstaller unpacks to sys._MEIPASS; run from source, ffmpeg/ is next to this file
    return getattr(sys, "_MEIPASS", os.path.dirname(os.path.abspath(__file__)))


def use_bundled_ffmpeg():
    bin_dir = os.path.join(bundle_dir(), "ffmpeg")
    if not os.path.isdir(bin_dir):
        return                                   # (from source: the system's ffmpeg)
    if os.name != "nt":
        for tool in ("ffmpeg", "ffprobe"):
            p = os.path.join(bin_dir, tool)
            if os.path.exists(p):
                os.chmod(p, 0o755)
    os.environ["PATH"] = bin_dir + os.pathsep + os.environ.get("PATH", "")


def clean_path(text):
    """A path as a terminal gives it when a folder is dropped on it."""
    p = text.strip()
    if len(p) >= 2 and p[0] == p[-1] and p[0] in "'\"":
        p = p[1:-1]
    elif os.name != "nt":
        p = p.replace("\\ ", " ").replace("\\(", "(").replace("\\)", ")").replace("\\'", "'")
    return os.path.expanduser(p)


def ask_folder():
    print("Action Max converter for the Game & Watch (retro-go SD)\n")
    print("Drag your \"actionmax\" folder (Daphne / Hypseus layout) into this window")
    print("and press Enter, or type its path:")
    while True:
        try:
            p = clean_path(input("> "))
        except EOFError:
            return None
        if p and os.path.isdir(p):
            return p
        print("That is not a folder. Try again:")


class MissingVideos:
    """Passes the script's output through, noting the videos it reports as not found."""
    MARK = "but not found: "

    def __init__(self, out):
        self.out, self.missing, self.line = out, [], ""

    def write(self, text):
        self.line += text
        while "\n" in self.line:
            done, self.line = self.line.split("\n", 1)
            if self.MARK in done:
                self.missing.append(done.split(self.MARK, 1)[1].strip())
        return self.out.write(text)

    def flush(self):
        self.out.flush()


def main():
    use_bundled_ffmpeg()
    args = [a for a in sys.argv[1:] if not a.startswith("-")]
    if any(a in ("-h", "--help") for a in sys.argv[1:]):
        actionmax_tool.main()
        return
    interactive = sys.stdin is not None and sys.stdin.isatty()
    folder = args[0] if args else (ask_folder() if interactive else ".")
    if not folder:
        return
    folder = os.path.abspath(folder)
    if not os.path.isdir(folder):
        print(f"ERROR: folder not found: {folder}")
        return
    os.chdir(folder)                             # out/ goes inside the actionmax folder
    print(f"Converting the games in {folder}\n")
    sys.argv = [sys.argv[0], folder]
    watch = MissingVideos(sys.stdout)
    sys.stdout = watch
    try:
        actionmax_tool.main()
    finally:
        sys.stdout = watch.out
    print(f"\nThe .gwld files are in {os.path.join(folder, actionmax_tool.OUT_DIR)}")
    if watch.missing:
        # (the usual cause: files taken out of their subfolder; the .txt gives the path)
        print("\nWARNING: some videos were not found, so those games are incomplete:")
        for m in watch.missing:
            print(f"   {m}")
        print("Each video must be where the game's .txt file says, relative to the actionmax")
        print("folder (e.g. 38ambushalley/video_38ambushalley.m2v goes in a 38ambushalley")
        print("subfolder), as in the Hypseus layout. Move them there, delete the incomplete")
        print(".gwld files from \"out\" and run the converter again.")


if __name__ == "__main__":
    try:
        main()
    finally:
        if sys.stdin is not None and sys.stdin.isatty():
            try:
                input("\nPress Enter to close...")
            except EOFError:
                pass

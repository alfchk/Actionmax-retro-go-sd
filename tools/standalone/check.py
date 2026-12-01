#!/usr/bin/env python3
"""Checks a standalone converter against actionmax_tool.py itself.

    check.py <converter executable> <ffmpeg bin dir> <test actionmax folder>

Runs both on copies of the test folder (make_test_data.py): the executable as a user
would (the folder on the command line), the script with the same ffmpeg first in the
PATH. Every .gwld must be byte for byte the same, and well formed: "GWLD" v1 header,
frame offset table, then per frame a JPEG (length + FFD8...FFD9) and 919 16-bit samples.
"""
import os, shutil, struct, subprocess, sys, tempfile

exe, ff_dir, data = (os.path.abspath(a) for a in sys.argv[1:4])
tool = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "actionmax_tool.py")
work = tempfile.mkdtemp(prefix="amcheck-")


def run(cmd, cwd, env=None):
    r = subprocess.run(cmd, cwd=cwd, env=env, stdin=subprocess.DEVNULL,
                       capture_output=True, text=True, timeout=1800)
    print(r.stdout)
    if r.returncode:
        print(r.stderr)
        sys.exit(f"FAIL: {cmd[0]} exited with {r.returncode}")


def gwlds(folder):
    out = os.path.join(folder, "out")
    return {f: open(os.path.join(out, f), "rb").read() for f in sorted(os.listdir(out)) if f.endswith(".gwld")}


def well_formed(name, b):
    magic, ver, n, _ = struct.unpack_from("<4sIIi", b, 0)
    assert (magic, ver) == (b"GWLD", 1), f"{name}: bad header"
    offs = struct.unpack_from(f"<{n}I", b, 16)
    pos = 16 + 4 * n
    for i, o in enumerate(offs):
        assert o == pos, f"{name}: frame {i} at {o}, expected {pos}"
        ln = struct.unpack_from("<I", b, o)[0]
        jpg = b[o + 4:o + 4 + ln]
        assert jpg[:2] == b"\xff\xd8" and jpg[-2:] == b"\xff\xd9", f"{name}: frame {i} is not a JPEG"
        pos = o + 4 + ln + 919 * 2
    assert pos == len(b), f"{name}: {len(b) - pos} bytes after the last frame"
    return n


try:
    a, s = os.path.join(work, "exe", "actionmax"), os.path.join(work, "script", "actionmax")
    shutil.copytree(data, a)
    shutil.copytree(data, s)
    run([exe, a], cwd=work)                       # (from anywhere: out/ goes in the folder)
    env = dict(os.environ, PATH=ff_dir + os.pathsep + os.environ.get("PATH", ""))
    run([sys.executable, os.path.abspath(tool)], cwd=s, env=env)
    got, want = gwlds(a), gwlds(s)
    if not want:
        sys.exit("FAIL: the script made no .gwld from the test data")
    if sorted(got) != sorted(want):
        sys.exit(f"FAIL: the converter made {sorted(got)}, the script {sorted(want)}")
    for name in want:
        n = well_formed(name, want[name])
        if got[name] != want[name]:
            sys.exit(f"FAIL: {name} differs from the script's")
        print(f"ok: {name}, {n} frames, {len(want[name])} bytes, identical to the script's")
finally:
    shutil.rmtree(work, ignore_errors=True)

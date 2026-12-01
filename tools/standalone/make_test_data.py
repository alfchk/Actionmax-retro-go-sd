#!/usr/bin/env python3
"""Synthetic "actionmax" folder for testing the standalone converter (no real game).

    make_test_data.py <ffmpeg> <dir>

<ffmpeg> needs the lavfi input, and the mpeg2video and vorbis encoders. It makes two
games in the layouts the script reads:

  sonicfury.txt    framefile whose first line is a subfolder ("video"), with
                   - a raw 525-line capture (720x528, so the yadif + crop path is taken),
                   - a 720x480 clip with its .ogg sound,
                   - a 640x480 clip with no .ogg and no sound (the silent path),
                   - video_menu.m2v (must be skipped);
  bluethunder.txt  entries directly in the folder, one listed video missing, upper-case
                   file name on disk (the case-insensitive lookup).
"""
import os, subprocess, sys

ff, out = sys.argv[1], sys.argv[2]
vid = os.path.join(out, "video")
os.makedirs(vid, exist_ok=True)


def run(*a):
    subprocess.run((ff, "-hide_banner", "-loglevel", "error", "-y") + a, check=True)


def m2v(path, size, secs):
    run("-f", "lavfi", "-i", f"testsrc2=size={size}:rate=30000/1001:duration={secs}",
        "-c:v", "mpeg2video", "-q:v", "4", "-f", "mpeg2video", path)


def ogg(path, secs, freq):
    run("-f", "lavfi", "-i", f"sine=frequency={freq}:sample_rate=44100:duration={secs}",
        "-c:a", "vorbis", "-strict", "-2", "-ac", "2", path)


m2v(os.path.join(vid, "intro.m2v"), "720x528", 1.5)
m2v(os.path.join(vid, "stage1.m2v"), "720x480", 2.2)
ogg(os.path.join(vid, "stage1.ogg"), 2.0, 440)
m2v(os.path.join(vid, "stage2.m2v"), "640x480", 1.3)
m2v(os.path.join(vid, "video_menu.m2v"), "720x480", 1)
with open(os.path.join(out, "sonicfury.txt"), "w") as f:
    f.write("video\n\n0 intro.m2v\n900 stage2.m2v\n300 stage1.m2v\n5000 video_menu.m2v\n6000 stage1.ogg\n")

m2v(os.path.join(out, "BT_MAIN.M2V"), "720x480", 1.1)
ogg(os.path.join(out, "BT_MAIN.ogg"), 1.1, 880)
with open(os.path.join(out, "bluethunder.txt"), "w") as f:
    f.write("10 bt_main.m2v\n20 missing_clip.m2v\n")
print("test data in", out)

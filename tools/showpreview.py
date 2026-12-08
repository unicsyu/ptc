#!/usr/bin/env python3
"""Render the show's background videos with the pars under them.

    tools/showpreview.py MEDIA_DIR [TRACK ...] [--cues setups/cuesheet.txt]
                         [--out preview] [--seconds S]

For each track in the cue sheet (setups/cuesheet.txt), runs every cue's look
through tests/fxrun.host.elf (the console's own Lua and helpers) from its
time to the next cue's, as if each cue were triggered exactly on time, and
writes OUT/trackN.mp4: the video on top, the 8 pars as boxes below, with the
audio. Build fxrun first: make -C tests fxrun.host.elf. Needs ffmpeg.
"""
import argparse
import os
import re
import subprocess
import sys

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FPS = 30
PARS = 8
W, VH, SH = 960, 540, 100


def parse(path):
    tracks, cur = [], None
    for line in open(path):
        line = line.split("#", 1)[0].split()
        if not line:
            continue
        if line[0] == "track":
            cur = {"n": int(line[1]), "file": line[2], "cues": []}
            tracks.append(cur)
        else:
            m, s = line[1].split(":")
            major, look = line[2].split(".")
            cur["cues"].append((int(m) * 60 + float(s), int(major), int(look), line[3] if len(line) > 3 else ""))
    return tracks


def duration(path):
    out = subprocess.run(["ffprobe", "-v", "error", "-show_entries", "format=duration", "-of", "csv=p=0", path],
                         capture_output=True, text=True, check=True).stdout
    return float(out)


def fx_file(n):
    for f in sorted(os.listdir(os.path.join(REPO, "fx"))):
        if re.match(r"%02d-.*\.lua$" % (20 + n), f):
            return os.path.join(REPO, "fx", f)
    sys.exit("no fx/%02d-*.lua for track %d" % (20 + n, n))


def strip(track, total):
    """Raw RGB frames (PARS x 1) for the whole track."""
    fxrun = os.path.join(REPO, "tests", "fxrun.host.elf")
    frames = round(total * FPS)
    out = bytearray(frames * PARS * 3)
    cues = track["cues"]
    for k, (t0, major, look, _) in enumerate(cues):
        t1 = cues[k + 1][0] if k + 1 < len(cues) else total
        f0, f1 = round(t0 * FPS), min(round(t1 * FPS), frames)
        if f1 <= f0:
            continue
        rgb = subprocess.run([fxrun, fx_file(major), str(PARS), str(FPS), "%.4f" % ((f1 - f0) / FPS), str(look)],
                             capture_output=True, check=True).stdout
        out[f0 * PARS * 3:f0 * PARS * 3 + len(rgb)] = rgb[:(f1 - f0) * PARS * 3]
    return bytes(out), frames


def boxes(raw, frames):
    """Each par as a box with a gap: 4 px per par (3 lit, 1 dark)."""
    out = bytearray(frames * PARS * 4 * 3)
    for f in range(frames):
        for i in range(PARS):
            px = raw[(f * PARS + i) * 3:(f * PARS + i) * 3 + 3]
            for j in range(3):
                o = ((f * PARS + i) * 4 + j) * 3
                out[o:o + 3] = px
    return bytes(out)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("media")
    ap.add_argument("tracks", nargs="*", type=int)
    ap.add_argument("--cues", default=os.path.join(REPO, "setups", "cuesheet.txt"))
    ap.add_argument("--out", default=os.path.join(REPO, "preview"))
    ap.add_argument("--seconds", type=float, help="only the first S seconds")
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    for tr in parse(a.cues):
        if a.tracks and tr["n"] not in a.tracks:
            continue
        video = os.path.join(a.media, tr["file"])
        total = duration(video)
        if a.seconds:
            total = min(total, a.seconds)
        raw, frames = strip(tr, total)
        dst = os.path.join(a.out, "track%d.mp4" % tr["n"])
        cmd = ["ffmpeg", "-v", "error", "-y", "-t", "%.3f" % total, "-i", video,
               "-f", "rawvideo", "-pix_fmt", "rgb24", "-s", "%dx1" % (PARS * 4), "-r", str(FPS), "-i", "pipe:0",
               "-filter_complex",
               "[0:v]fps=%d,scale=%d:%d,setsar=1[v];[1:v]scale=%d:%d:flags=neighbor,setsar=1[s];[v][s]vstack[o]"
               % (FPS, W, VH, W, SH),
               "-map", "[o]", "-map", "0:a?", "-c:v", "libx264", "-preset", "veryfast", "-crf", "26",
               "-pix_fmt", "yuv420p", "-c:a", "aac", "-b:a", "128k", "-shortest", dst]
        subprocess.run(cmd, input=boxes(raw, frames), check=True)
        print(dst)


if __name__ == "__main__":
    main()

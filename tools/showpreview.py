#!/usr/bin/env python3
"""Render the show's background videos with the rig under them.

    tools/showpreview.py MEDIA_DIR [TRACK ...] [--cues setups/cuesheet.txt]
                         [--show shows/SHOW20.PTC] [--out preview] [--seconds S]

For each track in the cue sheet (setups/cuesheet.txt), plays the show file
through the engine with tests/showrun.host.elf, firing each cue exactly on
its time (as a Goto), and writes OUT/trackN.mp4: the video on top, then the
movers' beams (color, level, rough pan/tilt, the big one's zoom as width)
over the 8 pars as boxes, with the audio. The cues' looks run as on the
console, rave layer, drops and all, at the track's own tempo (the cue sheet's
bpm), as if tapped along with the video at its own speed. Build first: make show, and
make -C tests showrun.host.elf. Needs ffmpeg and PIL.
"""
import argparse
import math
import os
import subprocess
import sys

from PIL import Image, ImageDraw

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FPS = 30
W, VH, BH, PH = 960, 540, 150, 40   # video, beam area, par row heights


def parse(path):
    tracks, cur = [], None
    for line in open(path):
        line = line.split("#", 1)[0].split()
        if not line:
            continue
        if line[0] == "track":
            cur = {"n": int(line[1]), "file": line[2], "bpm": float(line[4]), "cues": []}
            tracks.append(cur)
        else:
            m, s = line[1].split(":")
            cur["cues"].append((int(m) * 60 + float(s), line[2], line[3] if len(line) > 3 else ""))
    return tracks


def duration(path):
    out = subprocess.run(["ffprobe", "-v", "error", "-show_entries", "format=duration", "-of", "csv=p=0", path],
                         capture_output=True, text=True, check=True).stdout
    return float(out)


def run(show, track, total):
    """Per frame, per patched channel: R G B dim pan tilt focus (0-255)."""
    cues = "".join("%.3f %s\n" % (t, cue) for t, cue, _ in track["cues"])
    p = subprocess.run([os.path.join(REPO, "tests", "showrun.host.elf"), "--bpm", str(track["bpm"]), show, str(FPS),
                        "%.3f" % total],
                       input=cues.encode(), capture_output=True, check=True)
    chans = []
    for line in p.stderr.decode().splitlines():
        if line.startswith("chans"):
            chans = [int(c) for c in line.split()[1:]]
        else:
            print(line, file=sys.stderr)
    return chans, p.stdout


def draw(chans, raw, frames):
    """Yield the rig panel (W x BH+PH, RGB bytes) for each frame."""
    n = len(chans)
    pars = [i for i, c in enumerate(chans) if c <= 8]
    movers = [i for i, c in enumerate(chans) if c >= 101]
    base = {101: 0.3, 102: 0.7, 103: 0.5}
    for fr in range(frames):
        row = raw[fr * n * 7:(fr + 1) * n * 7]
        img = Image.new("RGB", (W, BH + PH), (8, 8, 10))
        d = ImageDraw.Draw(img)
        for i in movers:
            r, g, b, dim, pan, tilt, focus = row[i * 7:i * 7 + 7]
            k = dim / 255.0
            col = (int(r * k), int(g * k), int(b * k))
            x0, y0 = base.get(chans[i], 0.5) * W, BH
            ang = math.radians(max(-80, min(80, (pan - 128) / 255.0 * 540 * 0.6)))
            length = BH * (0.75 + (tilt - 151) / 255.0 * 2.0)
            x1, y1 = x0 + length * math.sin(ang), y0 - length * math.cos(ang)
            width = 3 + (focus / 255.0 * 14 if chans[i] == 103 else 0)
            if k > 0.02:
                d.line([(x0, y0), (x1, y1)], fill=col, width=int(width))
            d.ellipse([x0 - 6, y0 - 6, x0 + 6, y0 + 6], fill=(60, 60, 60))
        pw = W // max(1, len(pars))
        for j, i in enumerate(pars):
            r, g, b, dim = row[i * 7:i * 7 + 4]
            k = dim / 255.0
            d.rectangle([j * pw + 6, BH + 6, (j + 1) * pw - 6, BH + PH - 6], fill=(int(r * k), int(g * k), int(b * k)))
        yield img.tobytes()


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("media")
    ap.add_argument("tracks", nargs="*", type=int)
    ap.add_argument("--cues", default=os.path.join(REPO, "setups", "cuesheet.txt"))
    ap.add_argument("--show", default=os.path.join(REPO, "shows", "SHOW20.PTC"))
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
        chans, raw = run(a.show, tr, total)
        frames = len(raw) // (len(chans) * 7)
        dst = os.path.join(a.out, "track%d.mp4" % tr["n"])
        cmd = ["ffmpeg", "-v", "error", "-y", "-t", "%.3f" % total, "-i", video,
               "-f", "rawvideo", "-pix_fmt", "rgb24", "-s", "%dx%d" % (W, BH + PH), "-r", str(FPS), "-i", "pipe:0",
               "-filter_complex", "[0:v]fps=%d,scale=%d:%d,setsar=1[v];[v][1:v]vstack[o]" % (FPS, W, VH),
               "-map", "[o]", "-map", "0:a?", "-c:v", "libx264", "-preset", "veryfast", "-crf", "26",
               "-pix_fmt", "yuv420p", "-c:a", "aac", "-b:a", "128k", "-shortest", dst]
        ff = subprocess.Popen(cmd, stdin=subprocess.PIPE)
        for panel in draw(chans, raw, frames):
            ff.stdin.write(panel)
        ff.stdin.close()
        if ff.wait():
            sys.exit("ffmpeg failed for track %d" % tr["n"])
        print(dst)


if __name__ == "__main__":
    main()

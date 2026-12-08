#!/usr/bin/env python3
"""Practice the show against the videos, in a browser, without PTC.

    tools/practice.py MEDIA_DIR [--port 8140] [--show shows/SHOW20.PTC]
                      [--cues setups/cuesheet.txt]

Serves http://127.0.0.1:8140/ (tools/practice.html): the background videos in
set order, with the rig drawn under them in sync (what the lights do when each
cue is fired on time), the cue to be on, the next one and the time to it, and
a Go key that scores your timing. Each track plays at --bpm (128: the DJ
matches the set to it), faster or slower than its own tempo as he'll play it;
T on the page switches to the original speed. Cue times stay on the video. Nothing is sent to the console: the cue
sheet's times are the show's time code, used only here.

On start, and whenever the show file or the cue sheet is newer than the cache,
it plays the show through the engine (tests/showrun.host.elf, as
tools/showpreview.py does) and remuxes each video to mp4 with AAC audio (the
browser can't play the .mov files' PCM audio; the picture is copied, not
re-encoded). The cache is preview/practice/. Build first: make show, and
make -C tests showrun.host.elf. Needs ffmpeg.
"""
import argparse
import http.server
import json
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import showpreview  # noqa: E402  (parse, duration, run)

REPO = showpreview.REPO
FPS = showpreview.FPS


def newer(path, *sources):
    return os.path.exists(path) and all(os.path.getmtime(path) >= os.path.getmtime(s) for s in sources)


def prepare(a):
    cache = os.path.join(REPO, "preview", "practice")
    os.makedirs(cache, exist_ok=True)
    show = {"fps": FPS, "bpm": a.bpm, "tracks": []}
    bpm = {}
    for line in open(a.cues):
        w = line.split()
        if w[:1] == ["track"]:
            bpm[int(w[1])] = (float(w[4]), float(w[6]))
    for tr in showpreview.parse(a.cues):
        n = tr["n"]
        src = os.path.join(a.media, tr["file"])
        mp4 = os.path.join(cache, "track%d.mp4" % n)
        if not newer(mp4, src):
            print("remuxing %s" % tr["file"], flush=True)
            subprocess.run(["ffmpeg", "-v", "error", "-y", "-i", src, "-c:v", "copy", "-c:a", "aac", "-b:a", "192k",
                            "-movflags", "+faststart", mp4 + ".tmp.mp4"], check=True)
            os.replace(mp4 + ".tmp.mp4", mp4)
        total = showpreview.duration(src)
        rig = os.path.join(cache, "track%d.rig" % n)
        meta = rig + ".json"
        if not (newer(rig, a.show, a.cues) and os.path.exists(meta)):
            print("playing track %d through the engine" % n, flush=True)
            chans, raw = showpreview.run(a.show, tr, total)
            with open(rig, "wb") as f:
                f.write(raw)
            json.dump(chans, open(meta, "w"))
        chans = json.load(open(meta))
        title = os.path.splitext(tr["file"])[0]
        title = re.sub(r"^\d+_", "", title).replace("_", " ")
        show["tracks"].append({
            "n": n, "title": title, "duration": total, "bpm": bpm[n][0], "first": bpm[n][1], "chans": chans,
            "cues": [{"t": t, "cue": cue, "name": name, "keys": "g" + cue} for t, cue, name in tr["cues"]],
        })
    return cache, show


class Handler(http.server.BaseHTTPRequestHandler):
    cache = ""
    show = {}

    def log_message(self, fmt, *args):
        pass

    def send_file(self, path, ctype):
        size = os.path.getsize(path)
        start, end = 0, size - 1
        rng = self.headers.get("Range")
        m = re.match(r"bytes=(\d*)-(\d*)", rng or "")
        if m and (m.group(1) or m.group(2)):
            if m.group(1):
                start = int(m.group(1))
                if m.group(2):
                    end = min(int(m.group(2)), size - 1)
            else:
                start = max(0, size - int(m.group(2)))
            if start > end:
                self.send_response(416)
                self.send_header("Content-Range", "bytes */%d" % size)
                self.end_headers()
                return
            self.send_response(206)
            self.send_header("Content-Range", "bytes %d-%d/%d" % (start, end, size))
        else:
            self.send_response(200)
        self.send_header("Content-Type", ctype)
        self.send_header("Accept-Ranges", "bytes")
        self.send_header("Content-Length", str(end - start + 1))
        self.end_headers()
        with open(path, "rb") as f:
            f.seek(start)
            left = end - start + 1
            try:
                while left > 0:
                    chunk = f.read(min(1 << 20, left))
                    if not chunk:
                        break
                    self.wfile.write(chunk)
                    left -= len(chunk)
            except (BrokenPipeError, ConnectionResetError):
                pass  # the browser seeks by dropping requests

    def do_GET(self):
        p = self.path.split("?", 1)[0]
        if p == "/":
            return self.send_file(os.path.join(REPO, "tools", "practice.html"), "text/html; charset=utf-8")
        if p == "/show.json":
            body = json.dumps(self.show).encode()
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return
        m = re.match(r"^/(video|rig)/(\d+)$", p)
        if m:
            kind, n = m.group(1), int(m.group(2))
            path = os.path.join(self.cache, "track%d.%s" % (n, "mp4" if kind == "video" else "rig"))
            if os.path.exists(path):
                return self.send_file(path, "video/mp4" if kind == "video" else "application/octet-stream")
        self.send_error(404)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("media")
    ap.add_argument("--port", type=int, default=8140)
    ap.add_argument("--show", default=os.path.join(REPO, "shows", "SHOW20.PTC"))
    ap.add_argument("--cues", default=os.path.join(REPO, "setups", "cuesheet.txt"))
    ap.add_argument("--bpm", type=float, default=128, help="the tempo the DJ plays the set at (default 128)")
    a = ap.parse_args()
    Handler.cache, Handler.show = prepare(a)
    srv = http.server.ThreadingHTTPServer(("127.0.0.1", a.port), Handler)
    print("practice: http://127.0.0.1:%d/  (Ctrl+C to stop)" % a.port, flush=True)
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()

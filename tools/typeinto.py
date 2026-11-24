#!/usr/bin/env python3
"""Type command lines into a running host.elf window (X11), one at a time,
checking the reply color after each Enter (green = ok, yellow = warn/confirm,
red = error). Stops at the first line that is not ok (and presses Esc).

    tools/typeinto.py [--window ID] FILE       # one command line per line, '#' comments
    tools/typeinto.py [--window ID] -e LINE...

Lines may end with '  # comment'. A line '{F12}' / '{wait MS}' / '{confirm}' is
a key/pause. The window is found by name "PTC" (the 2560x1440 or 1280x720
client window, not the window-manager frame) unless --window is given.
"""
import subprocess, sys, time, tempfile, os
from PIL import Image

def sh(*a):
    return subprocess.run(a, capture_output=True, text=True).stdout

def find_window():
    for w in sh("xdotool", "search", "--name", "^PTC$").split():
        info = sh("xwininfo", "-id", w)
        width = int(info.split("Width:")[1].split()[0])
        height = int(info.split("Height:")[1].split()[0])
        if width % 1280 == 0 and height % 720 == 0 and width // 1280 == height // 720:
            return w, width // 1280
    sys.exit("no PTC client window found")

def shot(win):
    f = tempfile.mktemp(suffix=".png")
    subprocess.run(["import", "-window", win, f], capture_output=True)
    im = Image.open(f).convert("RGB")
    os.unlink(f)
    return im

def reply_color(win, scale):
    """Dominant text color of the tip/reply line (logical y 648..664)."""
    im = shot(win)
    g = y = r = 0
    for py in range(648 * scale, 664 * scale, scale):
        for px in range(16 * scale, 900 * scale, scale):
            R, G, B = im.getpixel((px, py))
            if G > 180 and R < 120 and B < 120: g += 1
            elif R > 200 and G > 160 and B < 100: y += 1
            elif R > 200 and G < 110 and B < 110: r += 1
    best = max((g, "ok"), (y, "warn"), (r, "error"))
    return best[1] if best[0] else "none"

def key(win, k):
    subprocess.run(["xdotool", "key", "--window", win, k])

def main():
    args = sys.argv[1:]
    win = None
    if args[:1] == ["--window"]:
        win, args = args[1], args[2:]
    if args[:1] == ["-e"]:
        lines = args[1:]
    else:
        lines = [l.split("  #")[0].rstrip() for l in open(args[0]) if l.strip() and not l.lstrip().startswith("#")]
    if win:
        scale = int(sh("xwininfo", "-id", win).split("Width:")[1].split()[0]) // 1280
    else:
        win, scale = find_window()
    for line in lines:
        if line.startswith("{wait "):
            time.sleep(int(line[6:-1]) / 1000)
            continue
        if line == "{confirm}":
            key(win, "Return")
        elif line.startswith("{") and line.endswith("}"):
            key(win, line[1:-1])
            time.sleep(0.3)
            print(f"key {line}")
            continue
        else:
            subprocess.run(["xdotool", "type", "--window", win, "--delay", "15", line])
            time.sleep(0.15)
            key(win, "Return")
        status = "none"
        for _ in range(30):  # up to ~6 s (Save waits on the SD card)
            time.sleep(0.2)
            status = reply_color(win, scale)
            if status != "none":
                break
        print(f"{status:6} {line}")
        if status == "warn" and line != "{confirm}":
            continue  # a warning or a confirm prompt: the next line decides ({confirm})
        if status not in ("ok",):
            key(win, "Escape")
            sys.exit(f"stopped: '{line}' -> {status}")
    print("done")

main()

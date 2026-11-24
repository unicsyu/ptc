#!/usr/bin/env python3
"""Print what the Pi sends on the tty for N seconds: readtty.py SECONDS [/dev/ttyUSB0]"""
import sys, time, serial
s = serial.Serial(sys.argv[2] if len(sys.argv) > 2 else "/dev/ttyUSB0", 1152000, timeout=0.1)
end = time.time() + float(sys.argv[1])
while time.time() < end:
    d = s.read(4096)
    if d:
        sys.stdout.write(d.decode("latin-1"))
        sys.stdout.flush()

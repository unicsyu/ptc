#!/usr/bin/env python3
"""Host half of pos/uarttest.c: checks the PL011 + DMA link after bootloading.

    pi pos/uarttest.bin < /dev/null && python3 tools/uarttest.py [/dev/ttyUSB0]
"""
import os, sys, time
import serial

tty = sys.argv[1] if len(sys.argv) > 1 else "/dev/ttyUSB0"
s = serial.Serial(tty, 1152000, timeout=0.05)

def read_for(sec):
    out = b""
    end = time.time() + sec
    while time.time() < end:
        out += s.read(4096)
    return out

banner = read_for(1.5)
print("banner:", banner)
ok = b"PL011 up" in banner

def echo_test(name, payload, chunk=None):
    global ok
    s.reset_input_buffer()
    if chunk:
        for i in range(0, len(payload), chunk):
            s.write(payload[i:i + chunk])
            time.sleep(0.002)
    else:
        s.write(payload)
    got = read_for(2.5 + len(payload) / 50000)
    # drop status lines
    data = b"".join(l for l in got.split(b"\n") if not l.startswith(b"STATUS") )
    passed = payload in data
    print(f"{name}: sent {len(payload)}, received {len(got)} bytes -> {'PASS' if passed else 'FAIL'}")
    if not passed:
        import difflib
        sm = difflib.SequenceMatcher(None, payload, data, autojunk=False)
        for op in sm.get_opcodes():
            if op[0] != "equal":
                print("   ", op, payload[op[1]:op[2]][:20], data[op[3]:op[4]][:20])
    ok = ok and passed

echo_test("single byte", b"A")
echo_test("burst 3000", bytes((i * 7 + 13) % 251 + 1 for i in range(3000)).replace(b"\x04", b"\x05").replace(b"\n", b"\x0b"))
echo_test("64-byte chunks 6000", bytes(range(32, 127)) * 63 + b"end")
print(read_for(1.2))
s.write(b"\x04")
print("tail:", read_for(0.5))
print("RESULT", "PASS" if ok else "FAIL")

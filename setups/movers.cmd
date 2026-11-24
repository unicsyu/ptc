# Bench movers: types 2 and 3, patched as channels 101-103.
# Into a running console (types the keys):  tools/typeinto.py setups/movers.cmd
# Without the console (it must be closed):   host/ptcctl.host.elf --yes --file setups/movers.cmd

# Type 2: big mover, 19 ch. Pan 1, tilt 2, dimmer 8, zoom 13 as Focus,
# strobe (7) held open. Wheel on 9: evenly spaced below 50% (DMX 0-127),
# middle of each 8-wide step, in wheel order; >= 128 is auto rotation.
p2c19a8l1 2k13D7 255
p2w9 4 100 100 100+12 100 0 0+20 100 50 0+28 100 90 0+36 0 100 0+44 0 0 100+52 100 30 70+60 40 0 80+68 0 100 100+84 100 75 45+92 60 100 20+100 100 75 80+108 75 85 100+116 80 100 95

# Type 3: small mover, 11-channel mode (manual). Pan 1, tilt 3, dimmer 8,
# gobo (6) open, strobe (7) 0 = no strobe. Wheel on 5, manual ranges:
# white 0-9, red 10-19, green 20-29, blue 30-39, yellow 40-49, orange 50-59,
# light blue 60-69, pink 70-79 (split colors 80-139 and auto 140+ left out).
p3c11a8l1 3D6 0D7 0w5 5 100 100 100+15 100 0 0+25 0 100 0+35 0 0 100+45 100 90 0+55 100 50 0+65 40 70 100+75 100 40 70

# Patch: small movers at DMX 1 and 12, big mover at DMX 30 (uses 1-48).
pc101+102 3a1
pc103 2a30

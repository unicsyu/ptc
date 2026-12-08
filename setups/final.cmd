# The final show rig, in the classroom (viz/stage.txt has the positions):
#   1-8      DRGB pars on the floor under the whiteboards, facing up, at DMX 100, 108, ..., 156
#   101-102  the small movers, on the front desk row
#   103      the big mover, on the floor in front of the first row
# Into a running console (types the keys):  tools/typeinto.py setups/final.cmd
# Without the console (it must be closed):   host/ptcctl.host.elf --yes --file setups/final.cmd

# Type 2: big mover, 19 ch. Pan 1, tilt 2, dimmer 8, zoom 13 as Focus,
# strobe (7) held open. Wheel on 9, measured: one color per 8 DMX below 128,
# clean for 4 values (8k..8k+3), then a split while the wheel turns. Red is
# clean at 8-11. Each entry is 8k+2; open white is 0. The two repeat whites
# (74, 122) are left out; >= 128 is auto rotation.
p2c19a8l1 2k13D7 255
p2w9 0 100 100 100+10 100 0 0+18 100 50 0+26 100 90 0+34 0 100 0+42 0 0 100+50 100 30 70+58 40 0 80+66 0 100 100+82 100 75 45+90 60 100 20+98 100 75 80+106 75 85 100+114 80 100 95

# Type 3: small mover, 11-channel mode (manual). Pan 1, tilt 3, dimmer 8,
# gobo (6) open, strobe (7) 0 = no strobe. Wheel on 5, manual ranges:
# white 0-9, red 10-19, green 20-29, blue 30-39, yellow 40-49, orange 50-59,
# light blue 60-69, pink 70-79 (split colors 80-139 and auto 140+ left out).
p3c11a8l1 3D6 0D7 0w5 5 100 100 100+15 100 0 0+25 0 100 0+35 0 0 100+45 100 90 0+55 100 50 0+65 40 70 100+75 100 40 70

# Patch: small movers at DMX 1 and 12, big mover at DMX 30 (uses 1-48).
pc101+102 3a1
pc103 2a30

# Type 4: the DRGB par (as in fxdemo.cmd): 7 slots, Dimmer 1, R G B 2-4 (5-7 stay 0).
p4c7a1i2 3 4

# Pars 1-8, left to right as seen from the seats, every 8 addresses from 100.
pc1 4a100
pc2 4a108
pc3 4a116
pc4 4a124
pc5 4a132
pc6 4a140
pc7 4a148
pc8 4a156

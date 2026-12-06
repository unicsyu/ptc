# Effects demo on a DRGB par: 7 slots, Dimmer R G B on slots 1-4 (5-7 stay 0),
# at DMX 100, as channel 20. Four cues, each with its own effect:
#   g1  rainbow at full
#   g2  warm candle flicker
#   g3  blue breathing wave
#   g4  red flash: every g4, or c20e6, fires it again (decay 1.5 s)
# Run: host/ptcctl.host.elf --yes --file setups/fxdemo.cmd   (or tools/typeinto.py)

p4c7a1i2 3 4
pc20 4a100

# the effects, from fx/
E1
E2
E5
E6

# cue 1: full, colors cycling every 4 s
c20af
c20e2 0.25
rq1T2

# cue 2: warm white, flickering like a candle
c20eo
c20i100 45 5
c20e5 50 10
rq2T2

# cue 3: deep blue, breathing between 20 and 100 %
c20eo
c20i0 20 100a60
c20e1 0.3 80
rq3T3

# cue 4: dark red, flashing to full and decaying over 1.5 s
c20eo
c20a0i100 0 0
c20e6 1.5
rq4T0

g1T0

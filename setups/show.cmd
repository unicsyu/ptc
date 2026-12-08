# The show: the pars follow the background videos, the rave layer makes it
# hit (setups/cuesheet.txt says which cue goes where).
#   cue N.L     track N, look L: effect 20+N (fx/2N-*.lua) on pars 1-8 with
#               that look, then the rave layer (fx/12-rave.lua) on pars and
#               movers: punch, mover style and colors chosen per look
#   cue N.L.9   the same look as a drop: one bar of white strobe first
#   cue 99      the hit (fx/13-hit.lua): F11 / X-Touch F1 bumps it
# Repeated patterns are the same cue: Goto it on the video's cut (g1.3); going
# to it again, or Pause (Bump), restarts it. Everything follows the show's
# tempo: the looks, hits and colors count beats from their trigger, the
# movers move on the beat. The DJ plays the set at about 128, and the show
# file starts at 128 (make show); tap (F9 / Click) or Shift+jog to adjust.
# (An effect's last parameter, bpm, can pin one look to its own tempo; 0 =
# the show's.)
# Rave layer: c1t8+101t103e12 PUNCH DROP STYLE COLORS CYCLE
# Build the show file (the rig from final.cmd, then this): make show, which
# writes shows/SHOW20.PTC; in the console, S20 loads it.
# Or after setups/final.cmd, into a running console: tools/typeinto.py setups/show.cmd

# Every effect: the busking set (beat chases, pulses, sweeps, palettes, ...),
# the rave layer and the hit, then one per track.
E1
E2
E3
E4
E5
E6
E7
E8
E9
E10
E11
E12
E13
E21
E22
E23
E24
E25
E26
E27

# Stop whatever runs on the rig (starting one first, so the stop always has
# something to stop). Pars and movers at full, the movers aimed up over the
# room: the effects scale the dimmer, set the colors and move from there.
c1t8e21 1
c1t8+101t103eo
c1t8+101t103a100
c101t103l270 160

# The hit, cue 99: only the hit running.
c1t8+101t103e13
rq99T0
c1t8+101t103eo

# Track 1, Eat Sleep Rave Repeat
c1t8e21 1
c1t8+101t103e12 0 0 1 14 0
rq1.1T0
c1t8e21 2
c1t8+101t103e12 40 0 2 14 0
rq1.2T0
c1t8e21 3
c1t8+101t103e12 60 0 4 1 1
rq1.3T0
c1t8+101t103e12 . 1
rq1.3.9T0
c1t8e21 4
c1t8+101t103e12 70 0 3 1 4
rq1.4T0
c1t8+101t103e12 . 1
rq1.4.9T0
c1t8e21 5
c1t8+101t103e12 20 0 1 15 0
rq1.5T0
c1t8e21 6
c1t8+101t103e12 70 0 3 2 8
rq1.6T0
c1t8e21 7
c1t8+101t103e12 50 0 5 17 0
rq1.7T0

# Track 2, Come Back Home
c1t8+101t103eo
c1t8e22 1
c1t8+101t103e12 40 0 2 13 0
rq2.1T0
c1t8e22 2
c1t8+101t103e12 50 0 2 11 8
rq2.2T0
c1t8e22 3
c1t8+101t103e12 50 0 3 21 0
rq2.3T0
c1t8+101t103e12 . 1
rq2.3.9T0
c1t8e22 4
c1t8+101t103e12 30 0 1 18 0
rq2.4T0
c1t8e22 5
c1t8+101t103e12 60 0 4 13 0
rq2.5T0
c1t8e22 6
c1t8+101t103e12 70 0 3 3 4
rq2.6T0
c1t8+101t103e12 . 1
rq2.6.9T0
c1t8e22 7
c1t8+101t103e12 50 0 2 4 8
rq2.7T0
c1t8e22 8
c1t8+101t103e12 70 0 4 3 4
rq2.8T0
c1t8e22 9
c1t8+101t103e12 20 0 1 13 0
rq2.9T0
c1t8e22 10
c1t8+101t103e12 20 0 1 18 0
rq2.10T0

# Track 3, When the Summer Dies
c1t8+101t103eo
c1t8e23 1
c1t8+101t103e12 0 0 1 13 0
rq3.1T0
c1t8e23 2
c1t8+101t103e12 70 0 4 5 1
rq3.2T0
c1t8+101t103e12 . 1
rq3.2.9T0
c1t8e23 3
c1t8+101t103e12 70 0 3 5 2
rq3.3T0
c1t8+101t103e12 . 1
rq3.3.9T0
c1t8e23 4
c1t8+101t103e12 40 0 2 13 0
rq3.4T0
c1t8e23 5
c1t8+101t103e12 60 0 3 6 1
rq3.5T0
c1t8e23 6
c1t8+101t103e12 60 0 2 5 4
rq3.6T0
c1t8e23 7
c1t8+101t103e12 70 0 4 5 1
rq3.7T0
c1t8e23 8
c1t8+101t103e12 80 0 3 13 0
rq3.8T0
c1t8e23 9
c1t8+101t103e12 70 0 4 5 0.5
rq3.9T0
c1t8e23 10
c1t8+101t103e12 0 0 1 18 0
rq3.10T0

# Track 4, Dominator
c1t8+101t103eo
c1t8e24 1
c1t8+101t103e12 50 0 5 19 0
rq4.1T0
c1t8e24 2
c1t8+101t103e12 80 0 3 7 4
rq4.2T0
c1t8+101t103e12 . 1
rq4.2.9T0
c1t8e24 3
c1t8+101t103e12 70 0 4 19 0
rq4.3T0
c1t8+101t103e12 . 1
rq4.3.9T0
c1t8e24 4
c1t8+101t103e12 70 0 2 7 4
rq4.4T0
c1t8e24 5
c1t8+101t103e12 60 0 3 20 0
rq4.5T0
c1t8e24 6
c1t8+101t103e12 0 0 5 19 0
rq4.6T0

# Track 5, Pacha Acid
c1t8+101t103eo
c1t8e25 1
c1t8+101t103e12 20 0 1 13 0
rq5.1T0
c1t8e25 2
c1t8+101t103e12 20 0 1 17 0
rq5.2T0
c1t8e25 3
c1t8+101t103e12 70 0 3 8 1
rq5.3T0
c1t8+101t103e12 . 1
rq5.3.9T0
c1t8e25 4
c1t8+101t103e12 60 0 2 13 0
rq5.4T0
c1t8e25 5
c1t8+101t103e12 40 0 1 12 8
rq5.5T0
c1t8e25 6
c1t8+101t103e12 60 0 2 13 0
rq5.6T0
c1t8e25 7
c1t8+101t103e12 70 0 3 9 2
rq5.7T0
c1t8e25 8
c1t8+101t103e12 60 0 2 17 0
rq5.8T0
c1t8e25 9
c1t8+101t103e12 50 0 4 6 2
rq5.9T0
c1t8+101t103e12 . 1
rq5.9.9T0
c1t8e25 10
c1t8+101t103e12 70 0 3 10 1
rq5.10T0
c1t8e25 11
c1t8+101t103e12 0 0 1 13 0
rq5.11T0

# Track 6, Renegade Master
c1t8+101t103eo
c1t8e26 1
c1t8+101t103e12 30 0 1 18 0
rq6.1T0
c1t8+101t103e12 . 1
rq6.1.9T0
c1t8e26 2
c1t8+101t103e12 70 0 4 18 0
rq6.2T0
c1t8+101t103e12 . 1
rq6.2.9T0
c1t8e26 3
c1t8+101t103e12 20 0 5 18 0
rq6.3T0
c1t8e26 4
c1t8+101t103e12 60 0 3 13 0
rq6.4T0
c1t8e26 5
c1t8+101t103e12 80 0 4 18 0
rq6.5T0
c1t8e26 6
c1t8+101t103e12 0 0 1 18 0
rq6.6T0

# Track 7, Phantom
c1t8+101t103eo
c1t8e27 1
c1t8+101t103e12 10 0 1 13 0
rq7.1T0
c1t8e27 2
c1t8+101t103e12 70 0 4 13 0
rq7.2T0
c1t8+101t103e12 . 1
rq7.2.9T0
c1t8e27 3
c1t8+101t103e12 50 0 2 5 16
rq7.3T0
c1t8e27 4
c1t8+101t103e12 80 0 3 5 1
rq7.4T0
c1t8+101t103e12 . 1
rq7.4.9T0
c1t8e27 5
c1t8+101t103e12 60 0 2 13 0
rq7.5T0
c1t8e27 6
c1t8+101t103e12 40 0 5 13 0
rq7.6T0
c1t8e27 7
c1t8+101t103e12 70 0 4 5 1
rq7.7T0

# 7.5.1: 7.5 plus the movers, red, wandering (sweep) at intensity 0. Bump
# (Pause) fires the flash on them: up to full, back to dark over 0.5 s. Going
# into the cue fires it once too (a Goto starts its effects).
Cq7.5q7.5.1
g7.5.1
c101t103i100 0 0
c101t103l270 160
c101t103a0
c101t103e10 8 40 15 180
c101t103e6 0.5 100
uq7.5.1

# Leave the rig dark (pars at 0, nothing running) until the first Goto.
c1t8+101t103eo
c1t8a0

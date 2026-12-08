# The show's baseline: the pars follow the background videos (setups/cuesheet.txt
# says which cue goes where). Cue N.L = track N, look L: effect 20+N
# (fx/2N-*.lua) on pars 1-8 with that look, Time 0. Repeated patterns are the
# same cue: Goto it on the video's cut (g1.3); going to it again, or Pause
# (Bump), restarts the look. Each look counts beats from its trigger at the
# track's own BPM (the effect's second parameter; 0 = the tapped tempo).
# The movers are left dark (0) in every cue.
# Build the show file (the rig from final.cmd, then this): make show, which
# writes shows/SHOW20.PTC; in the console, S20 loads it.
# Or after setups/final.cmd, into a running console: tools/typeinto.py setups/show.cmd

# Every effect: the busking set (beat chases, pulses, sweeps, palettes, ...)
# to play on top, then one per track.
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
E21
E22
E23
E24
E25
E26
E27

# Stop whatever runs on the rig (starting one first, so the stop always has
# something to stop), movers off, pars at full: the effects scale the dimmer
# and set the color.
c1t8e21 1
c1t8+101t103eo
c101t103a0
c1t8a100

# Track 1, Eat Sleep Rave Repeat
c1t8e21 1
rq1.1T0
c1t8e21 2
rq1.2T0
c1t8e21 3
rq1.3T0
c1t8e21 4
rq1.4T0
c1t8e21 5
rq1.5T0
c1t8e21 6
rq1.6T0
c1t8e21 7
rq1.7T0

# Track 2, Come Back Home
c1t8eo
c1t8e22 1
rq2.1T0
c1t8e22 2
rq2.2T0
c1t8e22 3
rq2.3T0
c1t8e22 4
rq2.4T0
c1t8e22 5
rq2.5T0
c1t8e22 6
rq2.6T0
c1t8e22 7
rq2.7T0
c1t8e22 8
rq2.8T0
c1t8e22 9
rq2.9T0
c1t8e22 10
rq2.10T0

# Track 3, When the Summer Dies
c1t8eo
c1t8e23 1
rq3.1T0
c1t8e23 2
rq3.2T0
c1t8e23 3
rq3.3T0
c1t8e23 4
rq3.4T0
c1t8e23 5
rq3.5T0
c1t8e23 6
rq3.6T0
c1t8e23 7
rq3.7T0
c1t8e23 8
rq3.8T0
c1t8e23 9
rq3.9T0
c1t8e23 10
rq3.10T0

# Track 4, Dominator
c1t8eo
c1t8e24 1
rq4.1T0
c1t8e24 2
rq4.2T0
c1t8e24 3
rq4.3T0
c1t8e24 4
rq4.4T0
c1t8e24 5
rq4.5T0
c1t8e24 6
rq4.6T0

# Track 5, Pacha Acid
c1t8eo
c1t8e25 1
rq5.1T0
c1t8e25 2
rq5.2T0
c1t8e25 3
rq5.3T0
c1t8e25 4
rq5.4T0
c1t8e25 5
rq5.5T0
c1t8e25 6
rq5.6T0
c1t8e25 7
rq5.7T0
c1t8e25 8
rq5.8T0
c1t8e25 9
rq5.9T0
c1t8e25 10
rq5.10T0
c1t8e25 11
rq5.11T0

# Track 6, Renegade Master
c1t8eo
c1t8e26 1
rq6.1T0
c1t8e26 2
rq6.2T0
c1t8e26 3
rq6.3T0
c1t8e26 4
rq6.4T0
c1t8e26 5
rq6.5T0
c1t8e26 6
rq6.6T0

# Track 7, Phantom
c1t8eo
c1t8e27 1
rq7.1T0
c1t8e27 2
rq7.2T0
c1t8e27 3
rq7.3T0
c1t8e27 4
rq7.4T0
c1t8e27 5
rq7.5T0
c1t8e27 6
rq7.6T0
c1t8e27 7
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

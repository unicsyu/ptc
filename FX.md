# PTC effects (FX): Lua interface and definitions

Status: the engine (§3, §5, §7), the command line (§4) and cues (§6) are implemented:
`engine/src/fx.c`, `lua/port/fxvm.c`, `engine/src/cmd.c`; tests in `tests/fxtest.c`,
`tests/scripts/effects.ptc` and `tests/scripts/effects_cues.ptc`. Example effects are in `fx/`.
The wire format and the link (§8) are implemented too (`engine/src/wire.c`, `LM_FXDEF` in
`engine/src/link.c`), and checked on the Pi. The screen (§9) is done too (`gui/src/gui_engine.c`): output values in magenta on the Live tab,
Patch > Effects, `+n fx` in the Cue List, script errors under the command line. Questions are marked **Q1**, **Q2**, … and their answers (2026-12-06) are in §10.

## 1. Goals

- Effects are **scripts**, not a fixed menu: a chase, a rainbow, a circle, a flicker are each a few
  lines of Lua that the user can read, copy and change.
- An effect is **applied from the command line** like any other action (`c1t12 e3`), stored in
  **cues**, and saved with the show.
- The Pi and the host compute **the same values at the same time**. The host's mirror runs the same
  scripts with the same math (`pmath.c`), so the Live tab shows what the stage does without
  streaming every value over the link.
- A broken or slow script can't hurt the show: it is stopped with a message, DMX keeps running,
  and every other effect keeps going.

Not goals (for now): effects that read sensors or audio, effects that change cues or the selection,
more than one DMX universe.

## 2. Concepts

| term | what it is | where it lives |
|---|---|---|
| **definition** | one Lua script: a header (`fx { … }`) plus `render()` | slot 1–32 in the show; source file `fx/NN-name.lua` on the host |
| **instance** | a definition running on a list of channels, with parameter values and a start time | live state; recorded into cues |
| **parameter** | a number the definition declares (rate, size, spread, …) | per instance |
| **base value** | what the property would be without effects: the cue / fade / manual value | the engine, unchanged |
| **output** | base value combined with the effect's value (§5) | what goes to DMX |

Definitions are like fixture types: numbered slots in the show, defined once, used by many
instances. Effects never change base values; turning an effect off reveals the base again.

## 3. A definition

A definition is one file. Example, `fx/01-wave.lua`:

```lua
fx {
  name   = "wave",
  writes = { dim = "add" },          -- properties it drives, and how (§5)
  params = {                         -- order = order on the command line
    { "rate",   0.5, "Hz",  0, 10   },   -- name, default, unit, min, max
    { "size",   50,  "%",   0, 100  },
    { "spread", 360, "deg", 0, 3600 },
  },
}

function render(t, fix, p)
  local n = #fix
  for i, f in ipairs(fix) do
    local ph = t * p.rate + (i - 1) / n * p.spread / 360
    f.dim = p.size / 2 * wave("sine", ph)
  end
end
```

### 3.1 The header: `fx { … }`

| field | required | meaning |
|---|---|---|
| `name` | yes | shown in the tip line, the Effects view and errors (≤ 15 characters) |
| `writes` | yes | map of property → mode. Properties: `dim red green blue white pan tilt focus`. Modes: §5 |
| `params` | no | up to **8** parameters, each `{ name, default, unit, min, max }`. `unit` is display text only |
| `retrigger` | no | `true` for one-shot effects like a flash: starting the effect again on the same channels, or a Goto into a cue that has it, restarts its `t` at 0 instead of keeping its phase |
| `rate` | no | frames per second the effect needs: `"frame"` (default, every FX tick) or a number ≤ the FX tick rate, for slow effects that should cost less |

The header is checked when the definition is loaded; a bad header is a load error with the line
number, and the slot keeps its previous script.

### 3.2 `render(t, fix, p)`

Called once per FX tick for each running instance.

- `t`: seconds since the instance started (float, from the engine clock, so the Pi and the host agree).
- `p`: the instance's parameter values by name (`p.rate`). Already clamped to min/max.
- Globals `beat` and `bpm`: the show's tempo. `beat` counts beats (fractional) on one clock shared
  by every effect, so effects started at different times still hit the same beats; `bpm` is the
  current tempo. The tempo is tapped (X-Touch **Click**, F9 on the console) or set with Shift +
  jog; each tap lands on a beat, and the first tap of a sequence on a bar (a multiple of 4), so
  `math.floor(beat / 4)` counts bars. It travels in STATE (wire format 6), so the mirror computes
  the same beats as the Pi, give or take the link's latency. Beat-synced effects:
  `fx/07-beatchase.lua`, `08-pulse`, `09-bounce`, `10-sweep` (movers), `11-palette`, `12-rave`
  (punch, drop strobe and moving beams on pars and movers together), `13-hit`.
- `fix`: the instance's channels, **in the order they were selected**, one table each:

| field | read/write | meaning |
|---|---|---|
| `f.chan` | read | channel number |
| `f.base.dim`, `f.base.red`, … | read | the base value of each property, in command-line units |
| `f.has.dim`, `f.has.pan`, … | read | whether the fixture has that property (wheel fixtures report red/green/blue/white) |
| `f.dim`, `f.red`, … | **write** | this frame's effect value for a property in `writes`; `nil` = no effect this frame |

`#fix` is the number of channels; `i` in `ipairs(fix)` is the position (1-based), which is what
"spread" and chases use.

**Units are the command line's** (Q1, decided): dim/focus/colors 0–100 (%), pan/tilt in degrees within
the fixture's range. The engine clamps after blending, so scripts don't need to.

**`render` must be a pure function of `t`, `fix` and `p`** (Q5, decided: pure first, state later
if needed). The Pi renders at the FX tick rate and the host at its own frame rate; a script that
keeps memory between calls (a counter, a random walk) would drift apart on the two. Global
variables written by `render` are not forbidden by the language, but they are wrong here; the
Effects view flags a definition whose globals change after a frame (cheap check: count of globals).

*Later, stateful effects* (§12) can be added without breaking pure ones: a separate `step(dt, fix, p,
state)` function run at a fixed rate on both sides.

### 3.3 Helpers

Implemented in C (fast and identical on both sides), in every definition's environment:

| helper | returns |
|---|---|
| `wave(shape, phase)` | −1..1. `shape`: `"sine" "triangle" "square" "saw" "ramp"`. `phase` in cycles (1.0 = one period) |
| `pulse(phase, width)` | 0 or 1: on for the first `width` (0–1) of each cycle |
| `noise(i, t)` | 0..1, smooth deterministic noise for channel position `i` at time `t` (replaces `math.random`) |
| `hash(i, k)` | 0..1, a fixed pseudo-random number for integers `i`, `k` (random but repeatable per fixture) |
| `hsv(h, s, v)` | `r, g, b` in % from hue in degrees, saturation and value in % |
| `lerp(a, b, x)`, `clamp(x, lo, hi)`, `step(n, t, rate)` | the usual; `step` = which of `n` steps is current at time `t` |

Available Lua: the language, `math` (without `math.random`/`randomseed`), `table`, `ipairs/pairs`,
`select`, `tostring/tonumber`, `error`, `assert`, `print` (goes to the Pi log / host stdout).
Not available: `string`, `io`, `os`, `debug`, `require`, `load` of binary chunks.

## 4. Running effects: the command line

New tokens (free keys from `CMD.md` §1):

| key | token | display |
|---|---|---|
| `e` | Effect | `Effect` |
| `E` | Load Effect | `Load Effect` |

Grammar additions (`CMD.md` §2 style):

```
action      += effect_act
effect_act  := Effect n [num { num }]      ; start definition n on the selection, params in order
             | Effect Out                  ; stop every effect on the selection
             | Effect n Out                ; stop definition n on the selection
fx_load     := Load Effect n               ; (re)load fx/NN-*.lua into slot n
```

| keys | display | meaning |
|---|---|---|
| `c1t12e1` | Chan 1 Thru 12 Effect 1 | start "wave" on 1–12 with default parameters |
| `c1t12e1 2 80 180` | … Effect 1 2 80 180 | rate 2 Hz, size 80 %, spread 180° |
| `e1 0.2` | Effect 1 0.2 | on the current selection: rate 0.2, the other parameters keep their values, phase kept |
| `e1 . 80` | Effect 1 . 80 | keep the rate, size 80 (a lone `.` = keep this parameter, Q3 decided) |
| `c5eo` | Chan 5 Effect Out | stop all effects on channel 5 |
| `c1t12e1o` | … Effect 1 Out | stop only "wave" on 1–12 |
| `E1` | Load Effect 1 | reload `fx/01-*.lua`; running instances pick up the new script at the next frame |

While typing, the tip line names the parameter under the cursor: `Effect 1 (wave) 2 ‹size %›`.

Parameters not given keep their current value on a running instance, or take the default on a new
one. **Starting an effect on channels that already run the same definition** replaces that
instance's parameters and keeps its phase. **Starting it on an overlapping set** splits: the overlapping
channels leave the old instance and join the new one.

**Time**: `c1t12e1 Time 3` fades the effect in over 3 s (its output is scaled 0→1). `Effect Out
Time 3` fades it out. Without Time, effects start and stop at once.

## 5. Blending: how an effect combines with the base

Each property in `writes` has a mode:

| mode | output | use |
|---|---|---|
| `"add"` | base + effect | waves around a level: the cue sets 50 %, the effect swings ±20 |
| `"replace"` | effect (base ignored) | chases, color effects that own the property |
| `"scale"` | base × effect / 100 | dimmer effects that respect the cue level: the cue's 0 stays 0 |

After blending the result is clamped to the property's range. A fade-in/out (Time) mixes between the
base and the blended output, so every mode fades smoothly.

**Two instances writing the same property on the same channel** (Q4, decided): allowed; they
stack in start order, each blending onto the result of the one before (so `add` + `add` sum, a
later `replace` hides earlier ones). The Live tab marks such channels.

**Manual values** (`a50` on a channel with an effect): the base changes, the effect keeps running.
With `"add"` / `"scale"` you see the change; with `"replace"` you don't, so the action warns
"Effect 1 owns Dim on these channels".

## 6. Cues

A cue stores, besides its values, the effect instances running when it was recorded, **including
their parameters** (Q6, decided): `{definition, channels, params, fade-in}`. Rules:

- **Record / Update Cue** snapshot the running instances along with the values.
- **Goto Cue n**:
  - instances in the new cue that already run (same definition, same channels) **keep running
    and keep their phase**; their parameters fade to the new values over the cue time;
  - instances not running yet start, fading in over the cue time;
  - running instances that the new cue doesn't have fade out over the cue time and stop.
- A cue with no effects stops all effects (cues are complete snapshots, like their values).
- Goto puts the running effects back in the cue's stacking order: effects fading out underneath,
  then the cue's in the order it recorded them, kept ones included. A layer recorded on top of a
  look stays on top, even if it was already running from a cue that had it underneath.
- Manually started effects mark the cue *modified*, like manual values.

## 7. Engine and execution

- **One Lua state per side** (Pi, host), with a fixed arena (proposed 256 KB). Each definition is
  loaded into its own environment table, so two definitions can both have a `render` and their
  own locals. Helpers and the libraries are shared, read-only.
- **FX tick**: every **30 ms** (≈ one DMX frame) on the Pi; on the host, every displayed frame.
  For each instance, the engine fills `fix[i].base` from the current base values, calls `render`,
  reads back the written properties, blends (§5) and stores the result. `engine_tick` then builds
  `dmx[]` from base + effect values. The `fix` tables are built once per instance and reused, so a
  frame allocates nothing.
- **Budget**: each `render` call gets **10,000 Lua instructions** (≈ 11 ms on the Pi with the
  instruction cache; the 24-fixture wave above needs ≈ 3,600). Over budget, or any runtime error:
  that instance stops, its channels fall back to the base, and the status line shows
  `Effect 1 (wave) stopped: fx/01-wave.lua:7: attempt to …`. Other instances keep running.
  The total per FX tick is capped too (proposed 20,000); instances over the cap skip that frame.
- **Measured** (Pi, 700 MHz, instruction cache + branch prediction, `pos/luatest.c`): 24 fixtures,
  one `render` per frame with four `math.sin` each, 4.1 ms. One `sin` call ≈ 23 µs, so `wave()`
  in C with a table lookup is worth it for big rigs.
- **Determinism**: `t` comes from the engine clock (`now_ms - start_ms`), all math goes through
  `pmath.c`, and there is no randomness except `noise`/`hash`. The Pi and the host may sample
  different `t`s, but the value at any given `t` is identical.

## 8. Storage and the wire

- **Show file / wire format 4** adds:
  - `fx[1..32]`: script source text (≤ 4 KB each), loaded on both sides on receive;
  - running instances: `{slot, n_chans, chans[], n_params, params[], start_ms (as elapsed), fade}`;
  - per cue: the same instance records (start time not stored).
  Format 3 files still load (no effects).
- **Editing loop**: you edit `fx/NN-name.lua` in any editor on the host, then press `E` + n. Online,
  the host sends the text to the Pi in a `FXDEF` frame; both sides compile it, and the Pi's result
  (ok or the error with line number) comes back as the command result. Offline, it compiles
  locally. Pi saves (`s`) carry the scripts, so the stage doesn't need the host to run a show.
- The host keeps the files; the show keeps a copy. On load, if `fx/NN-*.lua` differs from the
  copy in the show, the Effects view shows it as *changed on disk*.

## 9. Screen

- **Live tab**: a channel with an effect shows a small `fx` mark on the properties the effect drives;
  the value shown is the output (base + effect), with the base in grey on hover/scroll.
- **Effects view** (Patch tab, third sub-view, next to Channels / Types): the 32 slots with name,
  parameters, `writes`, load status, and the running instances with their channels and parameters.
- **Status line**: errors from scripts, as above.

## 10. Questions

Decided (2026-12-06):
- **Q1 Units**: command-line units, % and degrees.
- **Q3 Parameters**: positional; a lone `.` keeps a parameter's current value (`e1 . 80`), and
  parameters left off the end keep theirs.
- **Q4 Overlap**: allowed; effects on the same property stack in start order.
- **Q5 Pure render**: pure first. Stateful effects are possible later (§12) if a real effect needs them.
- **Q6 Cues**: effects and their parameters are part of cues.

- **Q2 Blend modes**: add / replace / scale, chosen per property in `writes`.
- **Q7 Keys**: `e` Effect, `E` Load Effect.
- **Q8 Order**: selection order is the effect order (re-select in another order to change it).

## 11. More examples

Rainbow across the rig:

```lua
fx {
  name = "rainbow",
  writes = { red = "replace", green = "replace", blue = "replace" },
  params = { { "rate", 0.1, "Hz", 0, 5 }, { "spread", 360, "deg", 0, 3600 } },
}
function render(t, fix, p)
  for i, f in ipairs(fix) do
    local h = (t * p.rate * 360 + (i - 1) / #fix * p.spread) % 360
    f.red, f.green, f.blue = hsv(h, 100, 100)
  end
end
```

Circle for movers, around the cue's position:

```lua
fx {
  name = "circle",
  writes = { pan = "add", tilt = "add" },
  params = { { "rate", 0.25, "Hz", 0, 5 }, { "size", 20, "deg", 0, 180 }, { "spread", 0, "deg", 0, 360 } },
}
function render(t, fix, p)
  for i, f in ipairs(fix) do
    local ph = t * p.rate + (i - 1) / #fix * p.spread / 360
    f.pan  = p.size * wave("sine", ph)
    f.tilt = p.size * wave("sine", ph + 0.25)
  end
end
```

Step chase (one fixture on at a time):

```lua
fx {
  name = "chase",
  writes = { dim = "scale" },
  params = { { "rate", 4, "steps/s", 0, 30 }, { "width", 1, "fixtures", 1, 32 } },
}
function render(t, fix, p)
  local n = #fix
  local cur = step(n, t, p.rate)          -- 1..n
  for i, f in ipairs(fix) do
    f.dim = ((i - cur) % n < p.width) and 100 or 0
  end
end
```

Candle flicker:

```lua
fx {
  name = "flicker",
  writes = { dim = "scale" },
  params = { { "depth", 40, "%", 0, 100 }, { "speed", 8, "Hz", 0, 30 } },
}
function render(t, fix, p)
  for i, f in ipairs(fix) do
    f.dim = 100 - p.depth * noise(i, t * p.speed)
  end
end
```

## 12. Later: stateful effects (not in the first version)

How hard: moderate, and nothing in the first version has to change for it. The plan:

- A definition may add `step(dt, fix, p, state)`, with `state` a table the engine keeps per instance.
  `render` then reads `state` instead of keeping its own memory.
- `step` runs at a **fixed rate** (say every 30 ms of engine time, counted from the instance's
  start), on both sides. Because the math is identical and the steps fall on the same instants,
  the Pi and the host evolve the same state; the host catches up several steps at once if it is
  behind.
- What can still drift: inputs that reach the two sides at different moments, such as a manual
  `a50` that the Pi applies a few ms before the host. A stateful effect that reads `f.base` can
  diverge after such a change. Fix if it matters: the Pi sends the state of stateful instances
  in each STATE sync (a few hundred bytes), and the host resets to it.
- Randomness for stateful effects: `noise`/`hash` seeded by instance and step number, so random
  walks stay repeatable.

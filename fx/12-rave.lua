-- The rave layer, on top of a track's look, on pars and movers together
-- (c1t8+101t103), started after the look. b = beats since the trigger.
--   punch  every beat hits: the level falls this far (%) before the next one
--   drop   bars of white 16th strobe on everything when triggered (a drop)
--   style  how the movers move: 1 drift (slow, wide), 2 sweep (figure 8),
--          3 fan (fast, opposite, a kick up on each beat), 4 snap (a new aim
--          each beat, dark while moving), 5 up (straight up, 8th strobe)
--   colors the movers' color set (below); cycle: beats per color step, 0 = hold
-- Movement follows the tapped tempo (`beat`), so it never jumps on a cue;
-- hits, strobes and colors follow the trigger at `bpm` (0 = tapped).
fx {
  name = "rave",
  retrigger = true,
  writes = { dim = "scale", red = "replace", green = "replace", blue = "replace",
             pan = "add", tilt = "add", focus = "replace" },
  params = {
    { "punch",  50,  "%",     0, 100 },
    { "drop",   0,   "bars",  0, 4   },
    { "style",  2,   "style", 1, 5   },
    { "colors", 18,  "set",   1, 21  },
    { "cycle",  4,   "beats", 0, 32  },
    { "bpm",    0, "bpm",   0, 300 },
  },
}

local R, O, Y, G = { 100, 0, 0 }, { 100, 50, 0 }, { 100, 90, 0 }, { 0, 100, 0 }
local T, B, V, P = { 40, 70, 100 }, { 0, 0, 100 }, { 40, 0, 80 }, { 100, 40, 70 }
local W = { 100, 100, 100 }
local SETS = {
  { O, B, G, P }, { G, P, O, B }, { R, B, O, G, T, V, Y, P }, { O, G, B, V },
  { R, W }, { W, R }, { Y, V }, { R, T }, { R, G }, { P, T }, { V, O }, { P, V },
  { R }, { O }, { B }, { G }, { P }, { W }, { Y }, { V }, { T },
}

-- pan, tilt (degrees, added to the cue's aim) and dim (0..1) of mover m of n
local function move(style, bt, m, n, side)
  local ph = bt % 1
  if style == 1 then
    return 60 * side * wave("sine", bt / 32), 12 * wave("sine", bt / 16 + m / n), 1
  elseif style == 2 then
    local s = bt / 8 + (m - 1) / n
    return 45 * wave("sine", s), 20 * wave("sine", 2 * s), 1
  elseif style == 3 then
    local kick = (1 - ph) ^ 3
    return 70 * side * wave("triangle", bt / 4), -15 + 25 * kick, 1
  elseif style == 4 then
    local k = math.floor(bt)
    return 80 * (hash(m, k) - 0.5) * 2, 30 * (hash(m + 7, k) - 0.5), (ph < 0.15) and 0 or 1
  end
  return 0, -25, pulse(bt * 2, 0.5)
end

function render(t, fix, p)
  local b = t * ((p.bpm > 0) and p.bpm or bpm) / 60
  local env = 1 - p.punch / 100 * (1 - (1 - b % 1) ^ 2)
  local strobe = b < p.drop * 4
  local set = SETS[math.floor(p.colors)] or SETS[18]
  local step = (p.cycle > 0) and math.floor(b / p.cycle) or 0
  local style = math.floor(p.style)
  local n, m = 0, 0
  for _, f in ipairs(fix) do
    if f.has.pan then n = n + 1 end
  end
  for _, f in ipairs(fix) do
    if strobe then
      f.red, f.green, f.blue = 100, 100, 100
      f.dim = 100 * pulse(b * 4, 0.4)
    else
      f.dim = 100 * env
    end
    if f.has.pan then
      m = m + 1
      local side = (m % 2 == 1) and 1 or -1
      local pan, tilt, k = move(style, beat, m, n, side)
      f.pan, f.tilt = pan, tilt
      if not strobe then
        local c = set[(step + m - 1) % #set + 1]
        f.red, f.green, f.blue = c[1], c[2], c[3]
        f.dim = f.dim * k
      end
      if f.has.focus then
        f.focus = (style == 1) and 30 or (10 + 50 * (1 - b % 1) ^ 3)
      end
    end
  end
end

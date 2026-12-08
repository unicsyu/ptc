-- Track 7, Phantom (117 BPM): red, black and white blocks. One look per
-- repeated pattern, triggered on its cut (b = beats since the trigger). Looks:
--  1 small   a small red block in the middle
--  2 blocks  big red blocks, the left or the right half, new each beat
--  3 eq      red level meters on the left; PHANTOM in white every 4 bars
--  4 figure  white figure in the middle, red/black/white blocks every 8th
--  5 red     red field, a black square blinking somewhere each bar
--  6 shrink  red block in the middle, narrowing over 16 bars
--  7 checker red/white checker each beat, thinning out over 16 bars
fx {
  name = "t7 phantom",
  retrigger = true,
  writes = { dim = "scale", red = "replace", green = "replace", blue = "replace" },
  params = {
    { "look", 1,   "look", 1, 7   },
    { "bpm",  117, "bpm",  0, 300 },
  },
}

local R, W = { 100, 5, 5 }, { 100, 100, 100 }

local looks = {
  function(b, i, x, d)            -- small
    return R, (d < 0.3) and 0.6 or 0
  end,
  function(b, i, x)               -- blocks
    local left = hash(0, math.floor(b)) > 0.5
    local on = (x < 0.5) == left
    if hash(i, math.floor(b * 2)) > 0.85 then on = not on end
    return R, on and 1 or 0
  end,
  function(b, i, x)               -- eq
    if x < 0.4 then return R, 0.2 + 0.8 * hash(i, math.floor(b * 2)) end
    if x > 0.5 and x < 0.8 and b % 16 < 2 then return W, 1 end
    return R, 0
  end,
  function(b, i, x, d)            -- figure
    if d < 0.3 then return W, 1 end
    local v = hash(i, math.floor(b * 2))
    if v < 0.6 then return R, 1 end
    return W, (v < 0.75) and 1 or 0
  end,
  function(b, i)                  -- red
    local dark = math.floor(hash(0, math.floor(b / 4)) * 8) + 1
    return R, (i == dark and b % 4 >= 2) and 0 or 1
  end,
  function(b, i, x, d)            -- shrink
    return R, (d < clamp(1 - b / 64, 0.25, 1)) and 1 or 0
  end,
  function(b, i)                  -- checker
    if hash(i, math.floor(b)) > 1.1 - b / 64 then return R, 0 end
    return ((i + math.floor(b)) % 2 == 0) and R or W, 1
  end,
}

function render(t, fix, p)
  local b = t * ((p.bpm > 0) and p.bpm or bpm) / 60
  local look = looks[math.floor(p.look)] or looks[1]
  local n = #fix
  for i, f in ipairs(fix) do
    local x = (i - 0.5) / n
    local c, k = look(b, i, x, math.abs(x - 0.5) * 2)
    f.red, f.green, f.blue, f.dim = c[1], c[2], c[3], 100 * k
  end
end

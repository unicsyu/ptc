-- Track 5, Pacha Acid (129 BPM): cherries. One look per repeated scene,
-- triggered on its cut (b = beats since the trigger). Looks:
--  1 cherry  one red cherry in the middle, bobbing on the beat
--  2 pink    one pink cherry, teal stem
--  3 grid    rows of cherries scrolling, a teal stem hopping each beat
--  4 big     two big wobbly red cherries, lime stems between
--  5 purple  pink cherry on dark purple
--  6 dial    red dial, its needle going around once a bar
--  7 wave    red waveform running across, a lime cherry riding it
--  8 bigpink two big wobbly pink cherries
--  9 cream   black cherries on cream, red stems
-- 10 wave2   pink and teal waveforms
-- 11 outro   the cherry shrinking away over 8 bars
fx {
  name = "t5 pacha acid",
  retrigger = true,
  writes = { dim = "scale", red = "replace", green = "replace", blue = "replace" },
  params = {
    { "look", 1,   "look", 1, 11  },
    { "bpm",  129, "bpm",  0, 300 },
  },
}

local R, P, T, L = { 100, 8, 15 }, { 100, 10, 45 }, { 0, 80, 70 }, { 55, 100, 0 }
local D, C = { 25, 5, 45 }, { 100, 80, 55 }

local function two(b, i, x, d, c)  -- two wobbly cherries
  if d < 0.25 then return L, 0.35 end
  return c, (d < 0.8) and (0.8 + 0.2 * noise(i, b)) or 0.15
end

local looks = {
  function(b, i, x, d)            -- cherry
    local k = 1 - b % 1
    return R, (d < 0.3) and (0.8 + 0.2 * k * k) or 0
  end,
  function(b, i, x, d)            -- pink
    if d < 0.3 then return P, 1 end
    return T, (d < 0.55) and 0.3 or 0
  end,
  function(b, i, x)               -- grid
    if i == math.floor(b) % 8 + 1 then return T, 1 end
    return R, 0.6 + 0.4 * wave("sine", x * 4 + b / 2)
  end,
  function(b, i, x, d) return two(b, i, x, d, R) end,   -- big
  function(b, i, x, d)            -- purple
    if d < 0.3 then return P, 1 end
    return D, 0.5
  end,
  function(b, i, x, d)            -- dial
    if d > 0.6 then return R, 0.25 end
    return R, (i == 3 + math.floor(b) % 4) and 0.2 or 1
  end,
  function(b, i, x)               -- wave
    if math.abs(x - (b / 8) % 1) < 0.07 then return L, 1 end
    return R, 0.2 + 0.8 * math.abs(wave("sine", x * 2 - b)) * (0.6 + 0.4 * noise(i, b * 2))
  end,
  function(b, i, x, d) return two(b, i, x, d, P) end,   -- bigpink
  function(b, i, x, d)            -- cream
    if d < 0.25 then return R, 0.8 end
    return C, (d < 0.8) and 0.12 or 0.8
  end,
  function(b, i, x)               -- wave2
    return (i % 2 == 0) and P or T, 0.2 + 0.8 * math.abs(wave("sine", x * 2 - b))
  end,
  function(b, i, x, d)            -- outro
    return R, (d < 0.3 * clamp(1 - b / 32, 0, 1)) and 1 or 0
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

-- Track 3, When the Summer Dies (128 BPM): red-orange, white and black only.
-- One look per repeated pattern, triggered on its cut (b = beats since the
-- trigger). Looks:
--  1 intro   dim red in the middle (the two silhouettes)
--  2 face    the mask: background red/white swapping each beat, eyes opposite
--  3 lyrics  lyric cards: red, white and black blocks, new each beat
--  4 smoke   red with black smoke drifting through
--  5 bloomw  white with red petals, swapping each beat
--  6 spiral  red/white each bar, a dark spot going around
--  7 kaleido mirrored red/white/black, new each beat
--  8 red     red field with a hit on each beat
--  9 bloomr  red flowers blooming from the middle, mirrored, every half beat
-- 10 outro   grey, fading out over 4 bars
fx {
  name = "t3 summer dies",
  retrigger = true,
  writes = { dim = "scale", red = "replace", green = "replace", blue = "replace" },
  params = {
    { "look", 1,   "look", 1, 10  },
    { "bpm",  128, "bpm",  0, 300 },
  },
}

local R, W = { 100, 15, 4 }, { 100, 100, 100 }
local function rwk(v)             -- 0..1 -> red (most), white or black
  if v < 0.5 then return R, 1 end
  if v < 0.75 then return W, 1 end
  return R, 0
end

local looks = {
  function(b, i, x, d)            -- intro
    return R, clamp(0.6 - d, 0, 0.5)
  end,
  function(b, i, x, d)            -- face
    local bg = math.floor(b) % 2 == 0
    if d < 0.2 then return W, 0 end
    if d > 0.3 and d < 0.8 then bg = not bg end
    return bg and R or W, 1
  end,
  function(b, i)                  -- lyrics
    return rwk(hash(math.floor((i - 1) / 2), math.floor(b)))
  end,
  function(b, i, x)               -- smoke
    local s1, s2 = noise(1, b / 4), noise(2, b / 6)
    local gap = math.min(math.abs(x - s1), math.abs(x - s2))
    return R, clamp(gap * 8 - 0.3, 0, 1)
  end,
  function(b, i)                  -- bloomw
    return ((i + math.floor(b)) % 2 == 0) and R or W, 1
  end,
  function(b, i, x)               -- spiral
    local bg = (math.floor(b / 4) % 2 == 0) and R or W
    return bg, (math.abs(x - (b / 2) % 1) < 0.15) and 0 or 1
  end,
  function(b, i, x, d)            -- kaleido
    return rwk(hash(math.floor(d * 4), math.floor(b)))
  end,
  function(b)                     -- red
    local k = 1 - b % 1
    return R, 0.7 + 0.3 * k * k
  end,
  function(b, i, x, d)            -- bloomr
    local r = (b * 2) % 1
    if math.abs(d - r) < 0.25 then return W, 1 end
    return R, (hash(math.floor(d * 4), math.floor(b * 2)) > 0.8) and 0 or 1
  end,
  function(b, i)                  -- outro
    return { 60, 60, 60 }, clamp(1 - b / 16, 0, 1) * (0.2 + 0.1 * noise(i, b))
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

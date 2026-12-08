-- Track 1, Eat Sleep Rave Repeat (128 BPM). The pars follow the video.
-- One look per repeated pattern; trigger its cue on the video's cut (a
-- re-trigger restarts it). b = beats since the trigger, at `bpm` (0 = the
-- tapped tempo). Looks:
--  1 dots    orange dots growing from the middle, over 20 bars
--  2 orange  orange field filling in (2 full bars, then up over 8)
--  3 words   EAT SLEEP RAVE REPEAT: a beat each in the dim (text) bars; in the
--            bright bars between, EAT half a beat and SLEEP one and a half
--  4 icons   a bar each: words, blue moon, green ring, pink record
--  5 sleep   blue, shimmering
--  6 pairs   2 bars each: green bolt, pink record, orange chomp, blue blocks
--  7 repeat  pink, broken up, fading out over 4 bars
fx {
  name = "t1 eat sleep",
  retrigger = true,
  writes = { dim = "scale", red = "replace", green = "replace", blue = "replace" },
  params = {
    { "look", 1,   "look", 1, 7   },
    { "bpm",  128, "bpm",  0, 300 },
  },
}

local O, B, G, P = { 100, 30, 0 }, { 5, 15, 100 }, { 50, 100, 0 }, { 100, 8, 45 }
local WORD = { O, B, G, P }
local function word(b)            -- the color, and whether this bar is a bright one
  local h, bright = b % 4, math.floor(b / 4) % 2 == 1
  if not bright then return WORD[math.floor(h) + 1], false end
  return (h < 0.5) and O or ((h < 2) and B or ((h < 3) and G or P)), true
end

local looks = {
  function(b, i, x, d)            -- dots
    local g = clamp(b / 80, 0, 1)
    return O, clamp((g * 1.2 + 0.1 - d) * 4, 0, 1) * (0.25 + 0.75 * g)
  end,
  function(b)                     -- orange
    if b < 8 then return O, 1 end
    return O, (0.5 + 0.5 * clamp((b - 8) / 32, 0, 1)) * (0.85 + 0.15 * (1 - b % 1))
  end,
  function(b)                     -- words
    local c, bright = word(b)
    return c, (bright or b % 4 < 1) and 1 or 0.45
  end,
  function(b, i, x, d)            -- icons
    local q, h = math.floor(b / 4) % 4, b % 4
    if q == 0 then return WORD[math.floor(b) % 4 + 1], 1 end
    if q == 1 then return B, (x < 0.5) and 0.45 or 1 end
    if q == 2 then return G, (d < 0.3) and 0.5 or 1 end
    local spot = math.abs(x - (b / 2) % 1) < 0.12
    return P, spot and 0.1 or ((h < 2) and 1 or 0.45)
  end,
  function(b, i)                  -- sleep
    return B, 0.7 + 0.3 * noise(i, b)
  end,
  function(b, i, x)               -- pairs
    local q, half = math.floor(b / 8) % 4, math.floor(b / 2) % 2
    if q == 3 then return B, (hash(i, math.floor(b * 2)) > 0.4) and 1 or 0.15 end
    local c = (q == 0) and G or ((q == 1) and P or O)
    if q == 0 then return c, (half == 1 or x >= 0.5) and 1 or 0.35 end   -- dim half first
    if half == 0 then return c, 1 end                                    -- bright half first
    if q == 1 then return c, (math.abs(x - (b / 2) % 1) < 0.12) and 0.1 or 0.5 end
    return c, (math.abs(x - 0.6) < 0.15) and 0 or 0.4
  end,
  function(b, i)                  -- repeat
    return P, clamp(1 - b / 16, 0, 1) * ((hash(i, math.floor(b * 2)) > 0.3) and 1 or 0.2)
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

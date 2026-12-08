-- Track 2, Come Back Home (132 BPM). The pars follow the video: one look per
-- repeated scene, triggered on its cut (b = beats since the trigger). Looks:
--  1 ticket  red ticket in the middle; after 8 bars a row of them scrolls
--  2 laptop  lilac screen in the middle, orange base at the sides
--  3 key     teal key on dark purple
--  4 keycrm  dark key on cream
--  5 arrow   red arrow crossing left to right, once a bar
--  6 roads   cream, with a winding road that changes color every bar
--  7 sand    hourglass: cream, sand color every 2 bars, running out
--  8 torn    red, a colored paper on the right, new color every bar
--  9 door    red door in the dark
-- 10 doorcrm dark door on cream
fx {
  name = "t2 come back",
  retrigger = true,
  writes = { dim = "scale", red = "replace", green = "replace", blue = "replace" },
  params = {
    { "look", 1,   "look", 1, 10  },
    { "bpm",  132, "bpm",  0, 300 },
  },
}

local R, L, O, T = { 100, 12, 18 }, { 60, 25, 100 }, { 100, 45, 0 }, { 0, 85, 75 }
local D, C = { 25, 5, 45 }, { 100, 80, 55 }
local ROAD = { R, { 15, 40, 100 }, O, { 30, 90, 20 }, T, { 55, 20, 100 }, { 90, 65, 5 }, { 100, 20, 60 } }
local SAND = { O, { 30, 90, 20 }, { 10, 60, 100 }, { 55, 20, 100 } }

local looks = {
  function(b, i, x, d)            -- ticket
    if b < 32 then return R, clamp((0.45 - d) * 4, 0, 1) * (0.85 + 0.15 * wave("sine", b / 4)) end
    return R, 0.55 + 0.45 * wave("sine", x * 2 + b / 8)
  end,
  function(b, i, x, d)            -- laptop
    if d < 0.5 then return L, 0.85 + 0.15 * wave("sine", b / 8) end
    return O, 0.5
  end,
  function(b, i, x, d)            -- key
    if d < 0.5 then return T, 0.8 + 0.2 * wave("sine", b / 8) end
    return D, 0.4
  end,
  function(b, i, x)               -- keycrm
    return C, (x > 0.25 and x < 0.6) and 0.2 or 0.8
  end,
  function(b, i, x)               -- arrow
    return R, clamp(1 - math.abs(x - (b / 4) % 1) * 4, 0.1, 1)
  end,
  function(b, i, x)               -- roads
    if wave("sine", x * 1.5 + b / 8) > 0 then return ROAD[math.floor(b / 4) % 8 + 1], 1 end
    return C, 0.7
  end,
  function(b, i, x, d)            -- sand
    local s = 0.35 * (1 - (b / 8) % 1) + 0.1
    if d < s then return SAND[math.floor(b / 8) % 4 + 1], 1 end
    return C, 0.7
  end,
  function(b, i, x)               -- torn
    if x > 0.5 then return ROAD[math.floor(b / 4) % 8 + 1], 0.8 + 0.2 * (1 - b % 1) end
    return R, 0.9
  end,
  function(b, i, x, d)            -- door
    return R, (d < 0.3) and 1 or 0
  end,
  function(b, i, x, d)            -- doorcrm
    return C, (d < 0.3) and 0.1 or 0.75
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

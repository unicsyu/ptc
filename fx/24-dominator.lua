-- Track 4, Dominator (128 BPM): acid yellow and violet. One look per repeated
-- pattern, triggered on its cut (b = beats since the trigger). Looks:
--  1 words   BIGGER AND BOLDER: yellow words flashing on black
--  2 swap    yellow and violet, swapping every bar
--  3 icons   yellow with the black shape in the middle, violet on beat 3
--  4 stripes swapping every bar, with wavy stripes rippling across
--  5 violet  violet, the black words flickering
--  6 end     yellow for 7 beats, then out
fx {
  name = "t4 dominator",
  retrigger = true,
  writes = { dim = "scale", red = "replace", green = "replace", blue = "replace" },
  params = {
    { "look", 1,   "look", 1, 6   },
    { "bpm",  128, "bpm",  0, 300 },
  },
}

local Y, V = { 100, 85, 0 }, { 45, 10, 100 }

local looks = {
  function(b)                     -- words
    return Y, (hash(0, math.floor(b * 2)) > 0.25) and 1 or 0
  end,
  function(b)                     -- swap
    return (math.floor(b / 4) % 2 == 0) and Y or V, 1
  end,
  function(b, i, x, d)            -- icons
    local h = b % 4
    local c = (h >= 2 and h < 3) and V or Y
    return c, (d < 0.3) and 0.35 or 1
  end,
  function(b, i, x)               -- stripes
    local c = (math.floor(b / 4) % 2 == 0) and Y or V
    return c, 0.55 + 0.45 * wave("sine", x * 2 - b / 2)
  end,
  function(b, i)                  -- violet
    return V, (hash(i, math.floor(b * 2)) > 0.3) and 1 or 0.6
  end,
  function(b)                     -- end
    return Y, (b < 7) and 1 or 0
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

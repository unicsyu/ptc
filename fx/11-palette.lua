-- Steps through a palette every `beats` beats, the colors of the visuals in
-- the DJ set: burn orange, white, acid green, violet, pink. `spread` shifts
-- the channels along the palette (1 = neighbors one color apart; 0 = all the
-- same color). `colors` uses only the first n of them.
fx {
  name = "palette",
  writes = { red = "replace", green = "replace", blue = "replace" },
  params = {
    { "beats",  4, "beats",  0.25, 64 },
    { "spread", 0, "colors", 0,    5  },
    { "colors", 5, "colors", 1,    5  },
  },
}

local pal = {
  { 100, 25,  5   },  -- burn orange
  { 100, 100, 100 },  -- white
  { 60,  100, 0   },  -- acid green
  { 45,  0,   100 },  -- violet
  { 100, 20,  60  },  -- pink
}

function render(t, fix, p)
  local m = math.floor(p.colors)
  local cur = math.floor(beat / p.beats)
  for i, f in ipairs(fix) do
    local c = pal[(cur + math.floor((i - 1) * p.spread)) % m + 1]
    f.red, f.green, f.blue = c[1], c[2], c[3]
  end
end

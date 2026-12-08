-- A hit on the beat: every `every` beats each channel jumps to full and falls
-- off over `decay` (a fraction of the cycle) to `floor` %. `spread` delays the
-- channels across the selection (0 = all together; 1 = a ripple over a whole
-- cycle). Scales the cue level.
fx {
  name = "pulse",
  writes = { dim = "scale" },
  params = {
    { "every",  1,   "beats", 0.25, 16  },
    { "decay",  0.6, "cycle", 0.05, 1   },
    { "floor",  10,  "%",     0,    100 },
    { "spread", 0,   "cycle", 0,    4   },
  },
}

function render(t, fix, p)
  local n = #fix
  for i, f in ipairs(fix) do
    local ph = (beat / p.every - (i - 1) / n * p.spread) % 1
    local k = 1 - ph / p.decay
    if k < 0 then k = 0 end
    f.dim = p.floor + (100 - p.floor) * k * k
  end
end

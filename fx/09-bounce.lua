-- Odd and even channels (in selection order) take turns every `beats`
-- beats: left/right, inside/outside, depending on how they were selected.
-- `off` is the level of the resting half. Scales the cue level.
fx {
  name = "bounce",
  writes = { dim = "scale" },
  params = {
    { "beats", 1, "beats", 0.125, 16  },
    { "off",   0, "%",     0,     100 },
  },
}

function render(t, fix, p)
  local side = math.floor(beat / p.beats) % 2
  for i, f in ipairs(fix) do
    f.dim = ((i - 1) % 2 == side) and 100 or p.off
  end
end

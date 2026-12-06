-- Candle flicker: the cue level, dipping randomly (but repeatably) per channel.
fx {
  name = "flicker",
  writes = { dim = "scale" },
  params = {
    { "depth", 40, "%",  0, 100 },
    { "speed", 8,  "Hz", 0, 30  },
  },
}

function render(t, fix, p)
  for i, f in ipairs(fix) do
    f.dim = 100 - p.depth * noise(i, t * p.speed)
  end
end

-- Movers draw circles around their cue position.
--   size: radius in degrees; spread: phase difference across the channels
fx {
  name = "circle",
  writes = { pan = "add", tilt = "add" },
  params = {
    { "rate",   0.25, "Hz",  0, 5   },
    { "size",   20,   "deg", 0, 180 },
    { "spread", 0,    "deg", 0, 360 },
  },
}

function render(t, fix, p)
  local n = #fix
  for i, f in ipairs(fix) do
    local ph = t * p.rate + (i - 1) / n * p.spread / 360
    f.pan  = p.size * wave("sine", ph)
    f.tilt = p.size * wave("sine", ph + 0.25)
  end
end

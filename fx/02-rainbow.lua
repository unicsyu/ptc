-- Colors cycling around the hue circle, spread across the channels.
fx {
  name = "rainbow",
  writes = { red = "replace", green = "replace", blue = "replace" },
  params = {
    { "rate",   0.1, "Hz",  0, 5    },
    { "spread", 360, "deg", 0, 3600 },
  },
}

function render(t, fix, p)
  local n = #fix
  for i, f in ipairs(fix) do
    local h = (t * p.rate * 360 + (i - 1) / n * p.spread) % 360
    f.red, f.green, f.blue = hsv(h, 100, 100)
  end
end

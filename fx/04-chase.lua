-- One (or `width`) channels on at a time, stepping through the selection order.
-- Scales the cue level, so channels at 0 stay dark.
fx {
  name = "chase",
  writes = { dim = "scale" },
  params = {
    { "rate",  4, "steps/s",  0, 30 },
    { "width", 1, "channels", 1, 32 },
  },
}

function render(t, fix, p)
  local n = #fix
  local cur = step(n, t, p.rate)
  for i, f in ipairs(fix) do
    f.dim = ((i - cur) % n < p.width) and 100 or 0
  end
end

-- A sine wave on the dimmer, travelling across the channels.
--   rate:   cycles per second
--   size:   how far it swings, in % (half above, half below the cue level)
--   spread: phase difference across all channels, in degrees (360 = one full wave)
fx {
  name = "wave",
  writes = { dim = "add" },
  params = {
    { "rate",   0.5, "Hz",  0, 10   },
    { "size",   50,  "%",   0, 100  },
    { "spread", 360, "deg", 0, 3600 },
  },
}

function render(t, fix, p)
  local n = #fix
  for i, f in ipairs(fix) do
    local ph = t * p.rate + (i - 1) / n * p.spread / 360
    f.dim = p.size / 2 * wave("sine", ph)
  end
end

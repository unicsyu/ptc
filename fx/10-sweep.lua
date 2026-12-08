-- Movers swing around their cue position, one cycle every `beats` beats:
-- pan by +-`pan` degrees, tilt by +-`tilt` degrees (at twice the speed, so a
-- figure eight when both are set). `fan` offsets the movers' phases across
-- the selection, in degrees (180 with two movers: mirror images).
fx {
  name = "sweep",
  writes = { pan = "add", tilt = "add" },
  params = {
    { "beats", 8,   "beats", 1, 64  },
    { "pan",   40,  "deg",   0, 270 },
    { "tilt",  15,  "deg",   0, 135 },
    { "fan",   180, "deg",   0, 360 },
  },
}

function render(t, fix, p)
  local n = #fix
  for i, f in ipairs(fix) do
    local ph = beat / p.beats + (i - 1) / n * p.fan / 360
    f.pan = p.pan * wave("sine", ph)
    f.tilt = p.tilt * wave("sine", 2 * ph)
  end
end

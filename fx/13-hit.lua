-- A white hit on everything, on top of whatever runs: full white, falling
-- back over `decay` seconds, then it lets the look show again. It lives in
-- cue 99 and is fired by bumping that cue: F11 on the console, F1 on the
-- X-Touch (bq99). Every bump fires it again.
--   decay:  seconds to fall back
--   strobe: flashes per second while it falls (0 = one smooth hit)
fx {
  name = "hit",
  retrigger = true,
  writes = { dim = "add", red = "replace", green = "replace", blue = "replace", focus = "replace" },
  params = {
    { "decay",  0.4, "s",  0.05, 5  },
    { "strobe", 0,   "Hz", 0,    20 },
  },
}

function render(t, fix, p)
  local k = 1 - t / p.decay
  if k <= 0 then return end                  -- done: nothing written, the look shows
  k = k * k
  if p.strobe > 0 then k = k * pulse(t * p.strobe, 0.5) end
  for _, f in ipairs(fix) do
    f.dim = 100 * k                          -- add: up to full
    if k > 0.1 then
      f.red, f.green, f.blue = 100, 100, 100
      if f.has.focus then f.focus = 100 end  -- wide open
    end
  end
end

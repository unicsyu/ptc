-- A flash: jumps to `level` and falls back to the light's own level over
-- `decay` seconds, fast at first, then slow. Starting it again (c20e6, a Goto
-- into a cue that has it, or Pause/Bump) fires it again: that is what
-- retrigger does.
--   decay:     seconds to get back to the normal level
--   level:     how bright the flash is, in %
--   propdelay: with several channels, the delay from one channel to the next,
--              in selection order (0 = all at once; 0.1 = a quick ripple)
fx {
  name = "flash",
  retrigger = true,
  writes = { dim = "add" },
  params = {
    { "decay",     1,   "s", 0.05, 30  },
    { "level",     100, "%", 0,    100 },
    { "propdelay", 0,   "s", 0,    10  },
  },
}

function render(t, fix, p)
  for i, f in ipairs(fix) do
    local ti = t - (i - 1) * p.propdelay   -- this channel's own time since its flash
    local k = 0
    if ti >= 0 then
      k = 1 - ti / p.decay
      if k < 0 then k = 0 end
      k = k * k                            -- 1 at its flash, 0 after `decay` seconds
    end
    f.dim = (p.level - (f.base.dim or 0)) * k  -- add: base + (level - base) * k (no dimmer: skipped)
  end
end

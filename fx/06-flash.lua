-- A flash: jumps to `level` and falls back to the light's own level over
-- `decay` seconds, fast at first, then slow. Starting it again (c20e6, or a
-- Goto into a cue that has it) fires it again: that is what retrigger does.
--   decay: seconds to get back to the normal level
--   level: how bright the flash is, in %
fx {
  name = "flash",
  retrigger = true,
  writes = { dim = "add" },
  params = {
    { "decay", 1,   "s", 0.05, 30  },
    { "level", 100, "%", 0,    100 },
  },
}

function render(t, fix, p)
  local k = 1 - t / p.decay
  if k < 0 then k = 0 end
  k = k * k                      -- 1 at the trigger, 0 after `decay` seconds
  for i, f in ipairs(fix) do
    f.dim = (p.level - f.base.dim) * k   -- add: base + (level - base) * k
  end
end

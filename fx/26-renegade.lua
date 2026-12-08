-- Track 6, Renegade Master (~125 BPM, a breakbeat: tap it): grainy black and
-- white, the odd red. One look per repeated kind of shot, triggered on its
-- cut (b = beats since the trigger). Looks:
--  1 grain   dark, film grain flicker
--  2 teeth   brighter in the middle, a hit on each beat
--  3 spot    a white spotlight in the middle, breathing
--  4 lips    red lips
--  5 hits    white strobe hits on random pars, every 16th
--  6 outro   grain fading out over 8 bars
fx {
  name = "t6 renegade",
  retrigger = true,
  writes = { dim = "scale", red = "replace", green = "replace", blue = "replace" },
  params = {
    { "look", 1,   "look", 1, 6   },
    { "bpm",  125, "bpm",  0, 300 },
  },
}

local W, R = { 100, 100, 100 }, { 100, 5, 10 }

local looks = {
  function(b, i)                  -- grain
    return W, 0.08 + 0.25 * noise(i, b * 4)
  end,
  function(b, i, x, d)            -- teeth
    local k = 1 - b % 1
    return W, (1 - d * 0.7) * (0.4 + 0.3 * noise(i, b * 4) + 0.3 * k * k)
  end,
  function(b, i, x, d)            -- spot
    return W, clamp(1 - d * 1.6, 0, 1) * (0.8 + 0.2 * wave("sine", b / 8))
  end,
  function(b, i, x, d)            -- lips
    if d < 0.6 then return R, 1 end
    return W, 0.3
  end,
  function(b, i)                  -- hits
    return W, (hash(i, math.floor(b * 4)) > 0.6) and 1 or 0
  end,
  function(b, i)                  -- outro
    return W, clamp(1 - b / 32, 0, 1) * (0.08 + 0.25 * noise(i, b * 4))
  end,
}

function render(t, fix, p)
  local b = t * ((p.bpm > 0) and p.bpm or bpm) / 60
  local look = looks[math.floor(p.look)] or looks[1]
  local n = #fix
  for i, f in ipairs(fix) do
    local x = (i - 0.5) / n
    local c, k = look(b, i, x, math.abs(x - 0.5) * 2)
    f.red, f.green, f.blue, f.dim = c[1], c[2], c[3], 100 * k
  end
end

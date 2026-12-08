-- A chase locked to the tempo: one (or `width`) channels on at a time,
-- stepping through the selection order every `beats` beats (0.5 = eighths).
-- Scales the cue level, so channels at 0 stay dark. Tap the tempo (Click on
-- the X-Touch, F9 on the console); `beat` and `bpm` are globals (FX.md 3.2).
fx {
  name = "beatchase",
  writes = { dim = "scale" },
  params = {
    { "beats", 1, "beats",    0.125, 16 },
    { "width", 1, "channels", 1,     32 },
  },
}

function render(t, fix, p)
  local n = #fix
  local cur = math.floor(beat / p.beats) % n
  for i, f in ipairs(fix) do
    f.dim = ((i - 1 - cur) % n < p.width) and 100 or 0
  end
end

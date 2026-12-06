-- test effect: sets dim to the level parameter
fx {
  name = "level",
  writes = { dim = "replace" },
  params = { { "level", 50, "%", 0, 100 } },
}

function render(t, fix, p)
  for i, f in ipairs(fix) do
    f.dim = p.level
  end
end

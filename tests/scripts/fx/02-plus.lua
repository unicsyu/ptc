-- test effect: adds `amount` to dim (stacks on top of others)
fx {
  name = "plus",
  writes = { dim = "add" },
  params = { { "amount", 10, "%", 0, 100 }, { "unused", 1, "", 0, 5 } },
}

function render(t, fix, p)
  for i, f in ipairs(fix) do
    f.dim = p.amount
  end
end

-- test effect: fails after 0.1 s
fx { name = "boom", writes = { dim = "replace" } }

function render(t, fix, p)
  if t > 0.1 then
    local x = nil
    return x.y
  end
  for i, f in ipairs(fix) do f.dim = 100 end
end

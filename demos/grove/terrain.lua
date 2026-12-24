return function(ground, tree)
  return function(chunk, x, y, seed)
    local row = ground - y
    chunk:paint(rng.random_grid(seed, x, y, 64, 1, "gVJ"), 0, row, 64, 1)
    if x < 256 or x >= 384 then
      chunk:spawn(tree, 16 + rng.seed_mod(seed, 33), row - 1)
    end
  end
end

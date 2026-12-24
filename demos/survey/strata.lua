-- Each chunk contains one sealed seam. Adjacent sites sample the same
-- broad pressure field but have their own small variations in thickness.
return function(config, seed)
  return function(chunk, x, y)
    if x < config.left or x >= config.left + config.sites * 64 then return end
    chunk:fill("rock", 0, 0, 64, 64)
    local layer = y / 64
    for col = 0, 63 do
      local u = (x + col) / 128
      local roof = 4 + math.floor(16 * game.noise2d(seed, u, layer))
      local depth = 12 + math.floor(28 * game.noise2d(seed, u * 3, layer + 20))
      local oil = math.floor(depth * game.noise2d(seed, u, layer + 40))
      if oil > 0 then chunk:fill("oil", col, roof, 1, oil) end
      chunk:fill("water", col, roof + oil, 1, depth - oil)
    end
  end
end

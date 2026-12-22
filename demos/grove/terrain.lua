return function(config)
  local ground = config.ground
  return function(chunk, x, y, seed)
    local row = ground - y
    if row >= 0 and row < 64 then
      chunk:fill("rock", 0, row, 64, 64 - row)
      chunk:image("grass", game.random_grid(seed, x, y, 64, 1, "gVJ"), 64, 1)
      chunk:stamp("grass", 0, row)
    elseif row < 0 then
      chunk:fill("rock", 0, 0, 64, 64)
    end
    if row >= 1 and row <= 64 and (x < 256 or x >= 384) then
      chunk:spawn("tree", 16 + game.seed_mod(seed, 33), row - 1)
    end
  end
end

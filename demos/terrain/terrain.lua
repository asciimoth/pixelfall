-- The map worker loads this module in its own Lua state.
return function(config, map_seed)
  return function(chunk, x, y)
    -- All chunks in a column must agree on the surface, in any load order.
    local surface = 540 + game.seed_mod(game.seed_xy(map_seed, x, 0), 72)
    local row = math.max(0, surface - y)
    if row < 64 then
      chunk:fill("rock", 0, row, 64, 64 - row)
    end
  end
end

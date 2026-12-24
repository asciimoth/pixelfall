return function()
  return function(chunk, x, y, seed, width, height, group)
    if group ~= 1 then return end
    -- Work in group coordinates. The two baffles leave a winding passage.
    local function wall(left, top, w, h)
      chunk:fill("rock", left, top, w, h)
      chunk:paint(game.random_grid(seed, left, top, w, h, "NDN", nil, 8, 4), left, top, w, h)
    end
    wall(20, 32, 600, 12)
    wall(20, 328, 600, 12)
    wall(20, 44, 12, 284)
    wall(608, 44, 12, 284)
    wall(224, 148, 24, 180)
    wall(388, 44, 24, 130)
    wall(492, 268, 12, 60)
  end
end

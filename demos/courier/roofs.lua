-- Build all five lanes in one group so a roof can straddle chunk boundaries.
return function(config)
  return function(chunk, x, y, seed, width, height, group)
    if group ~= 1 then return end
    local function roof(left, top, length)
      chunk:fill("rock", left, top, length, 14)
      local bricks = game.random_grid(seed, left, top, length, 14, "NDNNm", nil, 8, 4)
      chunk:paint(bricks, left, top, length, 14)
      chunk:paint(("m"):rep(length * 2), left, top, length, 2)
      for _, edge in ipairs({left, left + length - 18}) do
        chunk:paint(("G"):rep(18 * 3), edge, top, 18, 3)
      end
    end

    for _, floor_y in ipairs(config.lanes) do
      local top, left = floor_y - y, 28
      for _, gap in ipairs(config.gaps) do
        roof(left, top, gap.x - left)
        left = gap.x + gap.width
      end
      roof(left, top, width - 28 - left)
    end
  end
end

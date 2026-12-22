return function()
  return function(chunk, x, y)
    if y < 512 then return end
    if y > 512 then
      chunk:fill("rock", 0, 0, 64, 64)
      return
    end
    local depth = math.max(0, 56 - math.abs(x - 320) / 4)
    if depth > 0 then chunk:fill("water", 0, 8, 64, depth) end
    if depth < 56 then chunk:fill("rock", 0, 8+depth, 64, 56-depth) end
  end
end

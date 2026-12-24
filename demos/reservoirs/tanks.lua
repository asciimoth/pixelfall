-- The group lets each wall cross the seam between the two rows of chunks.
return function()
  return function(chunk, x, y, seed, width, height, group)
    if group ~= 1 then return end
    for offset = 0, width - 64, 128 do
      chunk:fill("rock", offset, 0, 4, height)
      chunk:fill("rock", offset + 60, 0, 4, height)
      chunk:fill("rock", offset + 4, height - 4, 56, 4)
      chunk:fill("water", offset + 4, height - 72, 56, 68)
    end
  end
end

-- Compile the room's brush strokes into per-tile lists once per worker.
-- Later requests replay only strokes touching the requested tile, in order.
return function(layout, islands, station)
  local width, height = layout.width, layout.height
  local word, xy, mod = game.seed_word, game.seed_xy, game.seed_mod
  local floor, abs, min, max = math.floor, math.abs, math.min, math.max
  local tiles, shore = {}, {}
  local base = station and 0 or layout.surface
  local function add(x, y, command)
    local index = floor(y / 64) * (width / 64) + floor(x / 64)
    local list = tiles[index]
    if not list then
      list = {}
      tiles[index] = list
    end
    list[#list + 1] = command
  end

  -- Heights are relative to the starting station.
  local function box(x, y, w, h, material)
    if w <= 0 or h <= 0 then return end
    if y <= 368 and y + h > 368 then
      for col = x, x + w - 1 do shore[col] = material == "water" end
    end
    y = base + y
    local bottom, right = y + h, x + w
    while y < bottom do
      local rows = min(bottom - y, 64 - y % 64)
      local col = x
      while col < right do
        local cols = min(right - col, 64 - col % 64)
        add(col, y, {material, col % 64, y % 64, cols, rows})
        col = col + cols
      end
      y = y + rows
    end
  end

  local function house(x, y)
    for row = 0, 18 do box(x + 19 - row, y + row, 18 + 2 * row, 1, "wood") end
    box(x + 40, y + 1, 7, 11, "wood")
    box(x, y + 19, 56, 3, "wood")
    box(x + 4, y + 22, 48, 26, "wood")
    y = base + y
    for row = y - y % 64, y + 47, 64 do
      for col = x - x % 64, x + 55, 64 do
        add(col, row, {"house", x - col, y - row})
      end
    end
  end

  local function paint(chunk, x, y)
    local list = tiles[y / 64 * (width / 64) + x / 64]
    if not list then return end
    for i = 1, #list do
      local cmd = list[i]
      if cmd[1] == "house" then
        chunk:stamp("house", cmd[2], cmd[3])
      elseif cmd[1] == "turf" then
        chunk:paint(cmd[4], cmd[2], cmd[3], 1, #cmd[4])
      else
        chunk:fill(cmd[1], cmd[2], cmd[3], cmd[4], cmd[5])
      end
    end
  end

  -- Suspended sluice, catch basins and open hopper.
  box(0, 315, 134, 54, "rock")
  box(510, 315, 130, 54, "rock")
  box(32, 129, 157, 9, "rock")
  box(32, 76, 8, 53, "rock")
  for x = 41, 184 do
    local h = 59 - floor(abs(x - 108) * 4 / 5)
    box(x, 129 - h, 1, h, "sand")
  end
  box(156, 226, 100, 8, "rock")
  box(385, 226, 100, 8, "rock")
  box(251, 46, 9, 86, "rock")
  box(380, 46, 9, 86, "rock")
  box(260, 67, 120, 56, "water")
  box(260, 123, 120, 9, "wood")
  box(457, 112, 151, 9, "rock")
  box(457, 71, 8, 41, "rock")
  box(600, 71, 8, 41, "rock")
  box(465, 84, 135, 28, "water")
  box(134, 347, 376, 22, "water")
  box(279, 313, 82, 56, "rock")
  box(291, 310, 58, 3, "ember")
  box(492, 260, 8, 55, "rock")
  box(500, 306, 72, 9, "rock")
  house(578, 267)
  for x = 0, 118 do
    local h = floor((119 - x) / 2)
    box(x, 315 - h, 1, h, "sand")
  end
  box(172, 98, 30, 31, "sand")
  if station then
    box(0, 369, 640, 15, "rock")
    box(640, 0, 1, 384, "rock")
    box(0, 384, 640, 1, "rock")
    return paint
  end

  -- Ledges down to the lake, a stone viaduct and a high reservoir.
  box(405, 46, 40, 6, "rock")
  box(640, 315, 170, 54, "rock")
  for i = 0, 6 do
    local x, y = 640 + 48 * i, 65 + 21 * i
    box(x, y, 36, 6, "rock")
    box(x + 6, y + 6, 24, 4, "rock")
  end
  box(852, 304, 384, 65, "water")
  box(810, 211, 42, 158, "rock")
  box(1236, 211, 64, 158, "rock")
  for i = 0, 2 do
    local x = 852 + 128 * i
    box(x, 211, 128, 8, i == 1 and "wood" or "rock")
    for j = 0, 49 do
      local h = floor(j * j / 50)
      box(x + 49 - j, 219, 1, h, "rock")
      box(x + 78 + j, 219, 1, h, "rock")
    end
    if i < 2 then
      box(x + 119, 219, 18, 150, "rock")
      box(x + 114, 264, 28, 7, "rock")
      box(x + 111, 357, 34, 12, "rock")
    end
  end
  box(966, 66, 8, 62, "rock")
  box(1114, 66, 8, 62, "rock")
  box(974, 82, 140, 38, "water")
  box(974, 120, 140, 8, "wood")
  house(699, 267)

  -- Steps into the quarry, two piles and a hanging hopper.
  for i = 0, 4 do
    local y = 230 + i * 19
    box(1300 + i * 38, y, 38, 369 - y, "rock")
  end
  box(1490, 345, 300, 24, "rock")
  box(1790, 306, 200, 63, "rock")
  for x = 1490, 1789 do
    local h = max(55 - floor(abs(x - 1550) * 4 / 5), 76 - floor(abs(x - 1744) * 4 / 5))
    box(x, 345 - h, 1, h, "sand")
  end
  for i = 0, 83 do
    local x = 1534 + i
    box(x, 84 + i, 8, 1, "rock")
    box(1738 - i, 84 + i, 8, 1, "rock")
    if i >= 32 then box(x + 8, 84 + i, 196 - 2 * i, 1, "sand") end
  end
  for i = 0, 31 do box(1640 - 2 * i, 84 + i, 4 * i, 1, "sand") end
  box(1618, 168, 44, 7, "wood")
  box(1816, 281, 24, 5, "wood")
  box(1896, 281, 24, 5, "wood")
  house(1840, 258)
  box(1924, 182, 56, 6, "wood")

  -- Timber causeway and sluices.
  box(1990, 306, 500, 7, "wood")
  box(1990, 332, 500, 37, "water")
  for i = 0, 4 do
    local x = 2036 + 100 * i
    box(x, 313, 8, 56, "wood")
    for j = 0, 21 do
      box(x - 22 + j, 313 + j, 4, 1, "wood")
      box(x + 26 - j, 313 + j, 4, 1, "wood")
    end
  end
  box(2490, 306, 70, 63, "rock")
  for i = 0, 1 do
    local x, y = 2040 + 250 * i, 80 + 48 * i
    box(x, y, 8, 64, "rock")
    box(x + 142, y, 8, 64, "rock")
    box(x + 8, y + 16, 134, 40, i == 1 and "oil" or "water")
    box(x + 8, y + 56, 134, 8, "wood")
    for j = 0, 4 do
      box(x + 45 - j * 12, y + 100 + j * 8, 60 + 24 * j, 8, "rock")
    end
  end

  -- Dunes, cistern and stepped roof.
  box(2560, 328, width - 2560, 41, "rock")
  for x = 2560, width - 1 do
    local h = 68 - floor(abs((x - 2560) % 200 - 100) * 4 / 5)
    box(x, 328 - h, 1, h, "sand")
  end
  for i = 0, 6 do box(2640 + i * 22, 190 - i * 17, 480 - 44 * i, 17, "rock") end
  box(2808, 88, 144, 20, "air")
  box(2808, 108, 144, 82, "water")
  box(2856, 190, 48, 17, "wood")
  for i = 0, 1 do
    local x = 2700 + i * 360
    box(x - 11, 207, 22, 26, "rock")
    box(x - 20, 233, 40, 6, "rock")
    house(x - 28, 82)
    box(x - 32, 130, 64, 6, "wood")
  end

  -- Extend each continuous pool or pier through the floor.
  local bed, first = height - 16 - base, 0
  for x = 1, width do
    if x == width or shore[x] ~= shore[first] then
      box(first, 369, x - first, bed - 369, shore[first] and "water" or "rock")
      first = x
    end
  end
  box(0, bed, width, 16, "rock")
  box(layout.shaft, 328, layout.shaft_width, height - base - 328, "air")

  local function island(center, top, radius)
    local seed = xy(islands, center, top)
    local rock, grass = word(seed, 1), word(seed, 2)
    for i = 0, 2 * radius do
      local x = center - radius + i
      local inset = radius - abs(i - radius)
      local depth = 6 + floor(inset / 2) + mod(word(rock, floor(i / 6)), 12)
      box(x, top - base, 1, depth, "rock")
      local turf = "g" .. string.rep("V", 1 + mod(word(grass, i), 4))
      add(x, top, {"turf", x % 64, top % 64, turf})
    end
  end
  island(500, 160, 92)
  house(490, 112 - base)
  island(2190, 94, 68)
  return paint
end

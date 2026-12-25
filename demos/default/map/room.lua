-- Compile the fixed terraces and tanks once. Native layers handle clipping,
-- including one-cell strokes that cross a tile boundary.
return function(layout, layers, station)
  local width, height = layout.width, layout.height
  local floor, abs, max = math.floor, math.abs, math.max
  local shore = {}
  local base = station and 0 or layout.surface

  local function box(x, y, w, h, material)
    if w <= 0 or h <= 0 then return end
    if y <= 368 and y + h > 368 then
      for col = x, x + w - 1 do shore[col] = material == "water" end
    end
    layers[#layers+1] = {kind="fill", x=x, y=base+y, width=w, height=h, material=material}
  end

  local function house(x, y)
    for row = 0, 18 do box(x + 19 - row, y + row, 18 + 2 * row, 1, "wood") end
    box(x + 40, y + 1, 7, 11, "wood")
    box(x, y + 19, 56, 3, "wood")
    box(x + 4, y + 22, 48, 26, "wood")
    local function stamp(chunk, left, top)
      chunk:stamp("house", x - left, base + y - top)
    end
    layers[#layers+1] = {kind="lua", x=x, y=base+y, width=56, height=48, generate=stamp}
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
    return
  end

  -- Keep the mixed pile between the boiler and the coal hopper.
  do
    local center, ledge, radius = 354, -76, 25
    local bottom, height = base + ledge, 1 + floor(radius * 4 / 5)
    box(center - radius - 4, ledge, 2 * radius + 9, 6, "rock")
    local function pile(chunk, left, top, seed, w, h)
      for x = max(left, center - radius), math.min(left + w - 1, center + radius) do
        local depth = 1 + floor((radius - abs(x - center)) * 4 / 5)
        for y = max(top, bottom - depth), math.min(top + h, bottom) - 1 do
          local grain = rng.random_int(seed, (y - top) * w + x - left, 2)
          chunk:fill(grain == 0 and "coal" or "potassium_salt", x - left, y - top, 1, 1)
        end
      end
    end
    layers[#layers+1] = {kind="lua", x=center-radius, y=bottom-height,
                         width=2*radius+1, height=height, generate=pile}
  end

  -- The ice ceiling returns steam to the tank as droplets.
  local ceiling, tank_floor, lava = -120, -41, -28
  box(216, ceiling, 68, -36 - ceiling, "rock")
  box(221, ceiling, 58, 4, "ice")
  box(221, ceiling + 4, 58, tank_floor - ceiling - 4, "air")
  box(221, tank_floor - 21, 58, 20, "water")
  box(213, ceiling, 8, 4, "rock")
  box(279, ceiling, 8, 4, "rock")
  box(226, -36, 48, 6, "rock")
  box(232, -30, 36, 12, "rock")
  box(242, lava, 16, 1, "lava")
  local pipe_left, pipe_width = 238, 24
  box(pipe_left, tank_floor + 1, pipe_width, lava - tank_floor - 2, "steel")
  -- A narrow tip limits the heat entering the longer pipe.
  box(246, lava - 1, 8, 1, "steel")
  box(221, tank_floor - 1, 58, 2, "steel")
  -- Ice protects the floor and teeth from rust while the steel heats up.
  box(221, tank_floor - 2, 58, 1, "ice")
  for x = pipe_left, pipe_left + pipe_width - 1, 2 do
    box(x, tank_floor - 2, 1, 1, "steel")
    box(x, tank_floor - 3, 1, 1, "ice")
  end

  -- Leave air around the stem so it can shed heat. The narrow tip limits the
  -- heat coming in while the wide floor spreads it below the propane pool.
  do
    local left, top, span = 477, -140, 52
    local floor_y, lava_y = -91, -75
    local center = left + span / 2
    box(left - 4, top, span + 8, floor_y - top + 2, "rock")
    box(left, top, span, 4, "ice")
    box(left, top + 4, span, floor_y - top - 4, "air")
    box(left, floor_y - 16, span, 16, "liquid_propane")
    box(left, floor_y, span, 2, "steel")
    box(center - 7, floor_y - 1, 14, 1, "steel")
    box(center - 5, floor_y + 2, 10, lava_y - floor_y - 3, "steel")
    box(center - 11, lava_y - 1, 22, 6, "rock")
    box(center - 6, lava_y, 12, 1, "lava")
    box(center - 2, lava_y - 1, 4, 1, "steel")
  end

  -- The ice ceiling returns rising propane to the pool as droplets.
  box(52, 145, 60, 64, "rock")
  box(56, 149, 52, 55, "air")
  box(56, 149, 52, 5, "ice")
  box(56, 198, 52, 6, "liquid_propane")

  -- Ledges down to the lake, a stone viaduct and a high reservoir.
  box(405, 46, 40, 6, "rock")
  -- Hang the coal hopper over the first ledge. The wooden plug can burn away.
  do
    local center, top, depth, throat, wall = 420, -100, 44, 4, 5
    for row = 0, depth - 1 do
      local half = throat + floor((depth - 1 - row) * 3 / 5)
      box(center - half - wall, top + row, wall, 1, "rock")
      box(center + half, top + row, wall, 1, "rock")
      if row >= 5 then box(center - half, top + row, 2 * half, 1, "coal") end
    end
    box(center - throat - wall, top + depth, wall, 4, "rock")
    box(center + throat, top + depth, wall, 4, "rock")
    box(center - throat, top + depth, 2 * throat, 4, "wood")
  end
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
    local function draw(chunk, left, y, _, _, _, _, map_seed)
      local word, roll = rng.seed_word, rng.random_int
      local seed = rng.seed_xy(word(map_seed, 2), center, top)
      local rock, grass = word(seed, 1), word(seed, 2)
      for x = max(left, center - radius), math.min(left + 63, center + radius) do
        local i = x - center + radius
        local inset = radius - abs(i - radius)
        local depth = 6 + floor(inset / 2) + roll(rock, floor(i / 6), 12)
        local first, last = max(top, y), math.min(top + depth, y + 64)
        if first < last then chunk:fill("rock", x - left, first - y, 1, last - first) end
        if top >= y and top < y + 64 then
          local turf = "g" .. string.rep("V", 1 + roll(grass, i, 4))
          chunk:paint(turf, x - left, top - y, 1, #turf)
        end
      end
    end
    layers[#layers+1] = {kind="lua", x=center-radius, y=top,
                         width=2*radius+1, height=64, generate=draw}
  end
  island(500, 160, 92)
  house(490, 112 - base)
  island(2190, 94, 68)
end

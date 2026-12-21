-- The complete ruin occupies a 640 by 320 group. All drawing uses the
-- group's own coordinate system, so a saved seed also works at a new site.
return function(chunk, seed)
  local word, xy, mod = game.seed_word, game.seed_xy, game.seed_mod
  local floor, abs = math.floor, math.abs
  local stone, moss, crown = word(seed, 1), word(seed, 2), word(seed, 3)
  local vines, leaves = word(seed, 4), word(seed, 5)
  local rubble, damage, breach = word(seed, 6), word(seed, 7), word(seed, 8)

  -- Sample the shade once per masonry block and reuse the painted course
  -- across overlapping tower walls. Moss follows the top of each new wall.
  local courses = {}
  local blocks = {m = string.rep("m", 13) .. "d", D = string.rep("D", 13) .. "d"}
  local function course(row)
    local line = courses[row]
    if not line then
      local shades = game.random_grid(stone, 0, row, 47, 1, "Dmmmm")
      line = shades:gsub(".", blocks)
      courses[row] = line
    end
    return line
  end
  local light = string.rep(string.rep("l", 13) .. "d", 47)
  local dark = string.rep("d", 658)
  local function masonry(left, top, width, height, material)
    chunk:fill(material or "rock", left, top, width, height)
    if material then return end
    local rows = {}
    for y = top, top + height - 1 do
      local row = floor(y / 7)
      local base = y % 7 == 6 and dark or y % 7 == 0 and light or course(row)
      local x = left + (row % 2) * 7
      rows[#rows + 1] = base:sub(x + 1, x + width)
    end
    chunk:paint(table.concat(rows), left, top, width, height)
    local first = floor(left / 6)
    local count = floor((left + width - 1) / 6) - first + 1
    local cover = game.random_grid(moss, first, top, count, 1, 3)
    local turf = {}
    for i = 1, count do
      turf[i] = cover:byte(i) == 0 and "\0\0\0\0\0\0" or "gggggg"
    end
    local top_row = table.concat(turf):sub(left % 6 + 1, left % 6 + width)
    local underside = top_row:gsub("g", "V")
    chunk:paint(top_row .. underside, left, top, width, 2)
  end

  local function arch(center, top, radius, bottom)
    for dx = -radius, radius do
      local y = top + floor(abs(dx) / 2) + floor(dx * dx / radius)
      masonry(center + dx, y, 1, bottom - y, "air")
    end
  end

  local function battlements(left, top, count)
    masonry(left, top, count * 18 - 6, 10)
    for i = 0, count - 1 do
      local height = mod(xy(crown, left, i), 5) ~= 0 and 12 or 4
      masonry(left + i * 18, top - height, 12, height)
    end
  end

  local function tower(center, top)
    masonry(center - 42, top, 85, 320 - top)
    battlements(center - 51, top, 6)
    for y = top + 18, 196, 56 do
      for i = -1, 1 do arch(center + i * 24, y, 7, y + 32) end
      masonry(center - 46, y + 35, 93, 6)
    end
    masonry(center - 49, 298, 99, 22)
    arch(center, 238, 26, 320)
  end

  local function ivy(left, top, width)
    for x = left, left + width - 1 do
      local length = 3 + mod(xy(vines, floor(x / 4), top), 32)
      local start = floor(top / 3)
      local samples = floor((top + length - 1) / 3) - start + 1
      local ink = game.random_grid(leaves, floor(x / 2), start, 1, samples, "gVVvv")
      local h = 0
      while h < length and chunk:material(x, top + h) == "rock" do h = h + 1 end
      if h > 0 then
        local trail = ink:gsub(".", "%0%0%0")
        chunk:paint(trail:sub(top % 3 + 1, top % 3 + h), x, top, 1, h)
      end
    end
  end

  -- A breached curtain wall with remnants of a timber walk.
  masonry(94, 202, 108, 118)
  battlements(94, 192, 6)
  arch(162, 224, 26, 320)
  masonry(202, 202, 27, 6, "wood")
  masonry(260, 202, 52, 6, "wood")
  for i = 0, 8 do
    local h = 6 + mod(word(rubble, i), 18)
    masonry(202 + i * 8, 320 - h, 8, h)
  end

  -- Two high spans lead into the keep.
  masonry(308, 158, 226, 162)
  battlements(308, 148, 13)
  for i = 0, 1 do
    local x = 393 + i * 84
    arch(x, 183, 34, 320)
    masonry(x - 18, 158, 36, 5, "wood")
  end
  tower(84, 76)
  tower(308, 30)
  tower(554, 98)
  for i = 0, 9 do
    masonry(526 + i * 8, 82, 8, 14 + i * 7 + mod(word(damage, i), 12), "air")
  end
  for i = 0, 7 do
    masonry(106 + i * 4, 60, 4, 25 + i * 6 + mod(word(breach, i), 10), "air")
  end
  ivy(42, 86, 20)
  ivy(266, 40, 13)
  ivy(324, 195, 24)
  ivy(429, 148, 26)
  ivy(516, 151, 14)

  -- Outer stairs and a fallen gate lintel.
  for i = 0, 3 do masonry(597 + i * 10, 264 + i * 14, 10, 56 - i * 14) end
  masonry(12, 308, 31, 12)
  masonry(22, 301, 18, 7)
end

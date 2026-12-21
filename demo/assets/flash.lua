local floor, min, max = math.floor, math.min, math.max
local radius, side = 48, 97
local rays = {
  {10, 0}, {9, 4}, {7, 7}, {4, 9}, {0, 10}, {-4, 9}, {-7, 7}, {-9, 4},
  {-10, 0}, {-9, -4}, {-7, -7}, {-4, -9}, {0, -10}, {4, -9}, {7, -7}, {9, -4}
}

-- Work in heat levels so overlapping puffs keep the hotter color.
local dark, smoke, red, orange, gold, white = 1, 2, 3, 4, 5, 6
local colors = { [0] = 0 }
for level, rgb in ipairs({0x48314c, 0x86516a, 0xe13436, 0xff7021, 0xffcf39, 0xfffee1}) do
  colors[level] = game.texture_index(rgb)
end

-- Round offsets toward the center on both sides of an axis.
local function tenth(n)
  if n < 0 then return -floor(-n / 10) end
  return floor(n / 10)
end

local function puff(pixels, noise, t, i, a, b)
  local phase = t + i * 7 % 5
  local size = (t < 3 and 4 + 3 * t or 15 - phase) + i % 3
  if size <= 0 then return end
  local distance = (t < 4 and 7 + t * 4 or 21 + floor(t / 2)) + i * 3 % 7
  local cx, cy = tenth(a * distance), tenth(b * distance) - floor(t * t / 16)
  local hot = phase < 7 and gold or phase < 11 and orange or smoke
  local cold = phase < 7 and orange or phase < 11 and red or dark
  -- Edge noise can extend a small puff two cells beyond its radius.
  local limit = size + 2
  for y = max(-radius, cy - limit), min(radius, cy + limit) do
    for x = max(-radius, cx - limit), min(radius, cx + limit) do
      local k = (y + radius) * side + x + radius + 1
      local d = (x - cx)^2 + (y - cy)^2 + noise:byte(k) - 6
      if d < size * size then
        pixels[k] = max(pixels[k] or 0, d * 2 < size * size and hot or cold)
      end
    end
  end
end

local function spark(pixels, t, i, a, b)
  local reach = 10 + 5 * t + i * 7 % 11
  local cx, cy = tenth(a * (reach - 6)), tenth(b * (reach - 6))
  for y = max(-radius, cy - 10), min(radius, cy + 10) do
    for x = max(-radius, cx - 10), min(radius, cx + 10) do
      local along, across = tenth(a * x + b * y), tenth(a * y - b * x)
      if along > reach - 12 and along <= reach and across^2 <= (reach - along) / 4 then
        pixels[(y + radius) * side + x + radius + 1] = t < 3 and white or gold
      end
    end
  end
end

local function frame(t, edge, gaps, noise)
  local pixels = {}
  for n, ray in ipairs(rays) do
    puff(pixels, noise, t, n - 1, ray[1], ray[2])
    if t < 8 then spark(pixels, t, n - 1, ray[1], ray[2]) end
  end
  local core = t < 3 and 11 + 6 * t or 35 - 4 * t
  local wave = 15 + t * 4
  local lines, line = {}, {}
  for y = -radius, radius do
    for x = -radius, radius do
      local k = (y + radius) * side + x + radius + 1
      local heat = pixels[k] or 0
      local d = x * x + y * y
      local r = d + edge:byte(k) - 42
      if core > 0 and r < core^2 then
        heat = t < 5 and r < floor(core^2 / 2) and white or t < 6 and gold or orange
      elseif t < 8 and d >= wave^2 and d < (wave + 2)^2 and gaps:byte(k) >= t then
        heat = t < 4 and white or gold
      end
      line[x + radius + 1] = colors[heat]
    end
    lines[y + radius + 1] = string.char(unpack(line))
  end
  return table.concat(lines)
end

return function(seed)
  -- All frames reuse the same 32-bit draw per 2 x 2 block.
  local function field(count)
    local half = radius + 1
    local grid = game.random_grid(seed, 0, 0, half, half, count, 32)
    local expanded = game.texture_resize(grid, half, half, half * 2, half * 2)
    return game.texture_crop(expanded, half * 2, half * 2, 0, 0, side, side)
  end
  local edge, gaps, noise = field(85), field(8), field(13)
  for t = 0, 14 do
    local image = game.image(frame(t, edge, gaps, noise), side, side, "flash-" .. t, true)
    game.bind_texture("flash", image, t + 1)
  end
end

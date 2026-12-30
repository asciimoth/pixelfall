local floor = math.floor
local index = texture.index

local function grain(seed)
  local edge, light = index(0x864134), index(0xffdf96)
  local dark, gold = index(0xc76a39), index(0xe68a48)
  -- Each streak spans five pixels, with twice as much dark wood as gold.
  local streaks = rng.random_grid(seed, 0, 0, 16, 8, string.char(gold, dark, dark), nil, 5)
  local pixels = {}
  for y = 0, 7 do
    for x = 0, 15 do
      local ink = streaks:byte(y * 16 + x + 1)
      if x == 0 or y == 7 then
        ink = edge
      elseif x == 2 and y == 2 then
        ink = light
      end
      pixels[#pixels + 1] = ink
    end
  end
  require("assets").grain = asset.image(data.bytes_pack(pixels), 16, 8, "grain", true)
end

local side, columns, rows, origin = 240, 6, 3, 288
local width = side * columns
local hills = {
  index(0x655479), index(0x3e4266), index(0x222e50), index(0x18213b), index(0x11192c)
}
local sun = index(0xffdfa1)
local stars = string.char(index(0xd4c4db)) .. string.rep("\0", 366)

-- Use panorama coordinates so the last segment meets the first peak and
-- neighboring tiles share the same slopes and surface detail.
local function ridges(peaks, detail)
  local heights = {}
  local step = 48
  for layer = 1, #hills do
    local k = layer - 1
    local ridge = {}
    local knots = rng.random_grid(peaks, 0, k, width / step, 1, 70)
    local rough = rng.random_grid(detail, 0, k, width / 3, 1, 4)
    for x = 0, width - 1 do
      local i, t = floor(x / step), x % step
      local a, b = knots:byte(i + 1), knots:byte((i + 1) % #knots + 1)
      local h = floor((a * (step - t) + b * t) / step)
      ridge[x] = 155 + k * 45 + h + rough:byte(floor(x / 3) + 1)
    end
    heights[layer] = ridge
  end
  return heights
end

local function forest(seed, ridge)
  local gaps = rng.random_grid(seed, 0, 0, width, 1, 10)
  local heights = rng.random_grid(seed, 0, 1, width, 1, 43)
  local branches = {}
  local x = 8
  while x < width - 8 do
    local h = 15 + heights:byte(x + 1)
    local top = ridge[x] + 3 - h
    for i = 0, h - 1 do
      local y = top + i
      local radius = floor((i % 10 + floor(i / 3)) / 4)
      branches[y] = branches[y] or {}
      for col = x - radius, x + radius do
        branches[y][col] = true
      end
    end
    x = x + 5 + gaps:byte(x + 1)
  end
  return branches
end

local function sky_tile(seed, left, top, heights, branches)
  local star_rows = math.min(side, 136 - top)
  local field = ""
  if star_rows > 0 then
    field = rng.random_grid(seed, left, top, side, star_rows, stars)
  end
  -- Above the sun only the stars are visible.
  local first = math.max(0, 160 - 29 - top)
  if first >= side then return field end
  local pixels = {}
  for j = first, side - 1 do
    local y = top + j
    local trees = branches[y]
    local dy = y - 160
    for i = 0, side - 1 do
      local x = left + i
      local dx = x - 429
      local ink = field:byte(j * side + i + 1) or 0
      if dx * dx + dy * dy <= 29 * 29 and not (dy > 8 and y % 6 == 0) then
        ink = sun
      end
      for layer = 1, #hills do
        if y >= heights[layer][x] then ink = hills[layer] end
      end
      if trees and trees[x] then ink = hills[4] end
      pixels[#pixels + 1] = ink
    end
  end
  return field:sub(1, first * side) .. data.bytes_pack(pixels)
end

local procedural = {side=side}

-- The lobby samples a few tiles from the same panorama without creating world assets.
function procedural.sky(art)
  local heights = ridges(rng.seed_word(art, 2), rng.seed_word(art, 3))
  local stars_seed = rng.seed_word(art, 4)
  local branches = forest(rng.seed_word(art, 5), heights[4])
  return function(left, top)
    return sky_tile(stars_seed, left, top, heights, branches)
  end
end

function procedural.setup(art)
  grain(rng.seed_word(art, 1))
  local tile_at = procedural.sky(art)
  local sky = texture.binding.sky
  for tile = 0, columns * rows - 1 do
    local left = tile % columns * side
    local top = floor(tile / columns) * side - origin
    local pixels = tile_at(left, top)
    sky[tile + 1] = asset.image(pixels, side, side, "sky-" .. tile, true)
  end
end

return procedural

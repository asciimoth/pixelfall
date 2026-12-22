local word, xy, mod = game.seed_word, game.seed_xy, game.seed_mod
local min, max = math.min, math.max
local west, sea = 640, 712
local make_room = require("map.room")
local castle = require("map.castle")

return function(layout, map_seed, station)
  local surface, width, height = layout.surface, layout.width, layout.height
  local shaft, shaft_width = layout.shaft, layout.shaft_width

  local castles = word(map_seed, 1)
  local islands = word(map_seed, 2)
  local firs = word(map_seed, 3)
  local props = word(map_seed, 4)
  local room = make_room(layout, islands, station)

  -- Each anchor belongs to one tile, even when the mask crosses a seam.
  local function populate(chunk, x, y)
    local function spawn(name, px, py, scope)
      if px >= x and px < x + 64 and py >= y and py < y + 64 then
        chunk:spawn(name, px - x, py - y, nil, word(xy(props, px, py), 0), scope)
      end
    end
    spawn("boat8", 1040, surface + 300)
    spawn("fir7", 1190, surface + 210)
    spawn("backbarrel", 1828, surface + 275)
    spawn("fir10", 2190, 93)
    spawn("backbox", 2240, surface + 301)
    spawn("barrel8", 2716, surface + 227)
    spawn("boat16", 206, surface + 339, "endless")

    -- The five rows fit one tile. Install them from the bottom up.
    if x == 1920 and y == 512 then
      for row = 0, 4 do
        for col = 0, 4 - row do
          spawn("barrel4", 1932 + row * 5 + col * 10, surface + 177 - row * 10)
        end
      end
    end
  end

  return function(chunk, x, y, seed, w, h, group)
    if group == 1 then
      castle(chunk, xy(castles, x, y))
    elseif x >= 0 and x < width and y >= 0 and y < height then
      room(chunk, x, y)
      if not station then populate(chunk, x, y) end
    elseif x < 0 then
      if y >= west then
        chunk:fill("rock", 0, 0, w, h)
      elseif y == west - 64 then
        local roll = xy(firs, x, y)
        if mod(roll, 4) == 0 then
          local dx = 14 + mod(roll, 36, 8)
          local size = 4 + mod(roll, 7, 16)
          chunk:spawn("fir" .. size, dx, 63, nil, word(xy(props, x + dx, y + 63), 0))
        end
      end
    elseif x >= width then
      local function layer(material, top, bottom)
        local first, last = max(top - y, 0), min(bottom - y, h)
        if last > first then chunk:fill(material, 0, first, w, last - first) end
      end
      layer("water", sea, sea + 56)
      layer("sand", sea + 56, sea + 72)
      layer("rock", sea + 72, y + h)
    elseif y >= height then
      chunk:fill("rock", 0, 0, w, h)
      if shaft >= x and shaft < x + w then
        chunk:fill("air", shaft - x, 0, shaft_width, h)
      end
    end
  end
end

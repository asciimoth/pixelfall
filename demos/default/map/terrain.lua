local word, xy, mod = rng.seed_word, rng.seed_xy, rng.seed_mod
local make_room = require("map.room")
local castle = require("map.castle")

return function(layout, props)
  local surface, width, height = layout.surface, layout.width, layout.height
  local west, sea = 640, 712
  local layers

  -- Each anchor belongs to one tile, even when its mask crosses a seam.
  local function spawn(prop, px, py, scope)
    local function place(chunk, x, y, _, _, _, _, map_seed)
      local sample = word(xy(word(map_seed, 4), px, py), 0)
      chunk:spawn(prop, px - x, py - y, nil, sample, scope)
    end
    layers[#layers+1] = {kind="lua", x=px, y=py, width=1, height=1, generate=place}
  end

  local function forest(chunk, x, y, _, _, _, group, map_seed)
    if group ~= 0 then return end
    local roll = xy(word(map_seed, 3), x, y)
    if mod(roll, 4) == 0 then
      local dx = 14 + mod(roll, 36, 8)
      local size = 4 + mod(roll, 7, 16)
      local sample = word(xy(word(map_seed, 4), x + dx, y + 63), 0)
      chunk:spawn(props.fir[size], dx, 63, nil, sample)
    end
  end

  local function ruin(chunk, x, y, _, _, _, _, map_seed)
    castle(chunk, xy(word(map_seed, 1), x, y))
  end

  layers = {
    {kind="fill", x=-2^31, width=2^31, y=west},
    {kind="fill", x=width, y=sea, height=56, material="water"},
    {kind="fill", x=width, y=sea+56, height=16, material="sand"},
    {kind="fill", x=width, y=sea+72},
    {kind="fill", x=0, width=width, y=height},
    {kind="fill", x=layout.shaft, width=layout.shaft_width, y=height, material="air"},
    {kind="lua", x=-2^31, width=2^31, y=west-64, height=64, generate=forest},
    {kind="lua", x=-1536, y=320, width=640, height=320, generate=ruin},
  }
  make_room(layout, layers)

  -- Keep the samples above the sand hopper, clear of the minimap and flight path.
  for i, material in ipairs(require("materials")) do
    local x, y = 26 + ((i - 1) % 7) * 26, surface + 6 - math.floor((i - 1) / 7) * 36
    if material.name == "molten_steel" then x, y = 208, surface + 6 end
    local function fill(name, dx, dy, width, height)
      layers[#layers+1] = {kind="fill", material=name, x=x+dx, y=y+dy, width=width, height=height}
    end
    fill("rock", 0, 0, 24, 28)
    fill("air", 2, 2, 20, 24)
    -- Leave room for a full brush of a second ingredient.
    fill(material.name, 2, 18, 20, 8)
  end
  spawn(props.boat[8], 1040, surface + 300)
  spawn(props.fir[7], 1190, surface + 210)
  spawn(props.background.barrel[8], 1828, surface + 275)
  spawn(props.fir[10], 2190, 93)
  spawn(props.background.box[10], 2240, surface + 301)
  spawn(props.barrel[8], 2716, surface + 227)
  spawn(props.boat[16], 206, surface + 339, "endless")
  for row = 0, 4 do
    for col = 0, 4 - row do
      spawn(props.barrel[4], 1932 + row * 5 + col * 10, surface + 177 - row * 10)
    end
  end
  -- The --regions benchmark reuses the starting tanks at a different height.
  local playable = #layers
  make_room(layout, layers, true)
  for i, layer in ipairs(layers) do layer.station = i > playable end
  world.map_generator(layers, {{x=-1536, y=320, columns=10, rows=5}})
end

local word, xy, roll = rng.seed_word, rng.seed_xy, rng.random_int
local floor, abs, max, min = math.floor, math.abs, math.max, math.min
local castle = require("map.castle")

local function island(center, top, radius)
  local function draw(chunk, left, y, _, width, height, _, map_seed)
    local seed = xy(word(map_seed, 2), center, top)
    local rock, grass = word(seed, 1), word(seed, 2)
    for x = max(left, center - radius), min(left + width - 1, center + radius) do
      local i = x - center + radius
      local inset = radius - abs(i - radius)
      local depth = 6 + floor(inset / 2) + roll(rock, floor(i / 6), 12)
      local first, last = max(top, y), min(top + depth, y + height)
      if first < last then chunk:fill("rock", x - left, first - y, 1, last - first) end
      if top >= y and top < y + height then
        local turf = "g" .. string.rep("V", 1 + roll(grass, i, 4))
        chunk:paint(turf, x - left, top - y, 1, #turf)
      end
    end
  end
  return {kind="lua", x=center-radius, y=top, width=2*radius+1, height=64,
          station=false, generate=draw}
end

local function ruin(chunk, x, y, _, _, _, _, map_seed)
  castle(chunk, xy(word(map_seed, 1), x, y))
end

return function(layout, props)
  local surface, width, height = layout.surface, layout.width, layout.height
  local room_top = 112
  local station_width, station_height, station_floor = 640, 384, 369
  local west, ground, sea = -2^31, 640, 712
  local ruin_x, ruin_y, ruin_width = -1536, 320, 640
  local layers = {
    {kind="fill", x=west, width=-west, y=ground},
    {kind="fill", x=width, y=sea, height=56, material="water"},
    {kind="fill", x=width, y=sea+56, height=16, material="sand"},
    {kind="fill", x=width, y=sea+72},
    {kind="fill", x=0, width=width, y=height},
    {kind="fill", x=layout.shaft, width=layout.shaft_width, y=height, material="air"},
    {kind="image", source="map/room.png", y=room_top, material="wood", station=false},
    -- The benchmark uses the starting tanks at its local origin. Close the
    -- right edge and replace the deep basins with a shallow floor for drain tests.
    {kind="image", source="map/room.png", src_y=surface-room_top,
     width=station_width, height=station_floor, material="wood", station=true},
    {kind="fill", y=station_floor, width=station_width,
     height=station_height-station_floor+1, station=true},
    {kind="fill", x=station_width, width=1, height=station_height, station=true},
    -- The propane enclosure intersects the scripted walkway.
    {kind="fill", x=52, y=145, width=60, height=64, material="air", station=true},
    island(500, 160, 92),
    island(2190, 94, 68),
    {kind="lua", x=ruin_x, y=ruin_y, width=ruin_width, height=ground-ruin_y, generate=ruin},
  }

  -- Scatter needs the fir and the support row in the same tile. Raise that
  -- row one cell on either side of the ruin to keep the masonry clear.
  for _, span in ipairs({{west, ruin_x}, {ruin_x + ruin_width, 0}}) do
    local x, span_width = span[1], span[2] - span[1]
    layers[#layers+1] = {kind="fill", x=x, width=span_width, y=ground-1, height=1}
    layers[#layers+1] = {kind="scatter", x=x, width=span_width, y=ground-64, height=64,
                         prop=props.fir[7], chance=25, seed=3}
  end

  -- Boats and stacked barrels need exact pivots. Each pivot belongs to
  -- one chunk even when the prop overlaps a seam.
  local function spawn(prop, px, py, scope)
    local function place(chunk, x, y, _, _, _, _, map_seed)
      local sample = word(xy(word(map_seed, 4), px, py), 0)
      chunk:spawn(prop, px - x, py - y, nil, sample, scope)
    end
    layers[#layers+1] = {kind="lua", x=px, y=py, width=1, height=1, station=false, generate=place}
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

  world.map_generator(layers, {{x=ruin_x, y=ruin_y, columns=10, rows=5}})
end

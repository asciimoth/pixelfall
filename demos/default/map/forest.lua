local roll = rng.random_int
local castle = require("map.castle")
local west = -2^31
local ruin = {x=-1536, y=320, columns=10, rows=5}
local clearing_end = -704

local function draw_castle(chunk, x, y, _, _, _, _, map_seed)
  castle(chunk, rng.seed_xy(rng.seed_word(map_seed, 1), x, y))
end

-- Only the trunk needs level ground. A full scatter box would reject most
-- hillsides because the tips of the lower branches overhang the slope.
local function forest(layers, fir)
  layers[#layers+1] = {kind="landscape", x=west, width=-west, y=576, height=176,
                       surface=622, amplitude=17, scale=92, seed=10, material="soil"}
  layers[#layers+1] = {kind="caves", x=west, width=-west, y=642, height=98, fade=20,
                       scale=14, threshold=50, seed=11, material="sand"}
  -- Level the castle foundation and the mine approach at the bottom of the tile.
  layers[#layers+1] = {kind="fill", x=ruin.x, width=clearing_end-ruin.x,
                       y=576, height=64, material="air"}
  layers[#layers+1] = {kind="lua", x=ruin.x, width=ruin.columns*64, y=ruin.y,
                       height=ruin.rows*64, generate=draw_castle}

  local function trees(chunk, _, _, seed)
    for i = 0, 1 do
      if roll(seed, i, 100) < 77 then
        local x = 11 + i * 32 + roll(seed, 2+i, 10)
        for y = 1, 63 do
          if chunk:material(x, y) == "soil" then
            chunk:spawn(fir[4 + roll(seed, 4+i, 11)], x, y-1)
            break
          end
        end
      end
    end
  end
  for _, span in ipairs({{west, ruin.x}, {clearing_end, 0}}) do
    layers[#layers+1] = {kind="lua", x=span[1], width=span[2]-span[1], y=576, height=64,
                         generate=trees}
  end
end

local function caves(layers)
  local function field(y, height, seed, scale, threshold, material, ink)
    layers[#layers+1] = {kind="caves", x=west, width=-west, y=y, height=height, seed=seed,
                         scale=scale, threshold=threshold, fade=64, material=material, ink=ink}
  end
  -- Overlap the two rock beds. Carve both after placing the mineral seams
  -- so passages cross the change in color without a solid horizontal divider.
  layers[#layers+1] = {kind="fill", x=west, width=-west, y=752, material="rock", ink="D"}
  field(704, 576, 20, 36, 166, "rock", "d")
  field(710, 570, 21, 12, 85, "rock", "m")
  field(710, 570, 21, 12, 47, "limestone")
  field(710, 570, 22, 20, 60, "sand")
  field(1152, nil, 30, 52, 256, "rock", "B")
  field(1152, nil, 31, 29, 102, "rock", "r")
  field(1152, nil, 32, 12, 60, "rock", "w")
  field(1152, nil, 33, 10, 32, "coal")

  -- A wider cut of the same field leaves moss and red seams on exposed rock.
  field(704, 592, 23, 46, 133, "rock", "v")
  field(1160, nil, 34, 57, 134, "rock", "R")
  field(704, 592, 23, 46, 118)
  field(704, 592, 24, 17, 65)
  field(1160, nil, 34, 57, 121)
  field(1160, nil, 35, 21, 62)
end

-- Cut the mine through the banks before sealing each basin with its lining.
local function ponds(layers)
  local basins = {}
  local function pool(x, y, width, height, seed, liquid, sand, bank, rim)
    layers[#layers+1] = {kind="caves", x=x-52, width=width+104, y=y-8, height=height+60,
                         seed=seed+50, scale=27, threshold=238, fade=48, material="rock", ink=bank}
    layers[#layers+1] = {kind="caves", x=x-32, width=width+64, y=y, height=height+48,
                         seed=seed+70, scale=13, threshold=89, fade=32, material="rock", ink=rim}
    basins[#basins+1] = {kind="reservoir", x=x, y=y, width=width, height=height,
                         seed=seed, material=liquid, lining="rock", ink=rim,
                         sand=sand, sediment="sand"}
  end
  for i = 0, 7 do
    local x = -384 - i * 512
    pool(x, 828 + i%3 * 88, 172, 84, 100+i, "water", 6, "d", "v")
    pool(x-144, 1376 + i%2 * 136, 212, 96, 120+i, "lava", 0, "B", "r")
  end
  return basins
end

local function vines(chunk, _, _, seed)
  for i = 0, 3 do
    local x = 2 + 16*i + roll(seed, i, 12)
    local y = roll(seed, 4+i, 32)
    while y < 52 and chunk:material(x, y) ~= "rock" do y = y + 1 end
    while y < 52 and chunk:material(x, y) == "rock" do y = y + 1 end
    local length = 0
    while y+length < 64 and chunk:material(x, y+length) == "air" do length = length + 1 end
    -- Keep headroom in narrow tunnels.
    local h = math.min(length-12, 6 + roll(seed, 8+i, 23))
    if h >= 4 then
      chunk:fill("wood", x, y, 1, h)
      chunk:paint(rng.random_grid(seed, x, y, 1, h, "vVVg"), x, y, 1, h)
      for j = 2, h-1, 3 do
        local side = x + (j%2 == 0 and 1 or -1)
        if chunk:material(side, y+j) == "air" then
          chunk:fill("wood", side, y+j, 1, 1)
          chunk:paint("g", side, y+j, 1, 1)
        end
      end
    end
  end
end

return function(layers, props)
  forest(layers, props.fir)
  caves(layers)
  local basins = ponds(layers)
  require("map.mine")(layers)
  for _, basin in ipairs(basins) do layers[#layers+1] = basin end
  layers[#layers+1] = {kind="lua", x=west, width=-west, y=768, height=384, generate=vines}
  layers[#layers+1] = {kind="scatter", x=west, width=-west, y=768, height=416,
                       seed=40, chance=80, prop=props.mushrooms}
  return ruin
end

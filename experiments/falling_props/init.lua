game.name = "Falling props"
game.seed = 57017
game.rules_version = "1"

world.define_materials {
  prop="wood", flame="fire",
  materials={
    {name="rock", type="solid", color=0x495573, pattern="brick", hardness=2, crack=2},
    {name="soil", type="solid", color=0x8a603e},
    {name="wood", type="solid", color=0x65a146, float=true, burn="fire", one_in=24},
    {name="sand", type="powder", color=0xffbb4d},
    {name="water", type="liquid", color=0x118af0, surface=0x90faff, alpha=145, quench=true},
    {name="lava", type="liquid", color=0xff641f, density=180, hot=true, random=false},
    {name="coal", type="powder", color=0x242238, burn="burning_powder", one_in=5},
    {name="burning_powder", type="powder", color=0xe87527, hot=true, lifetime=120, expire="fire"},
    {name="fire", type="gas", color=0xff492e, hot=true, lifetime=60, expire="smoke"},
    {name="smoke", type="gas", color=0xb4b2bf, alpha=110, lifetime=30, expire="air"},
    {name="steam", type="gas", color=0xd1f6ff, alpha=140},
  },
  reactions={
    {source="lava", target="water", self="rock", other="steam"},
    {source="burning_powder", target="water", self="coal", other="steam"},
    {source="fire", target="sand", other="sand"},
  },
}

local left, top, width, height = 64, 64, 640, 512
local center, floor_y = left + width/2, top + height/2
local radius = 32 -- The default demo's largest circular cutter.
local size = 2*radius + 1
local roll = rng.random_int

local function vines(chunk, _, _, seed)
  for i = 0, 3 do
    local x = 2 + 16*i + roll(seed, i, 12)
    local y = 1 + roll(seed, 4+i, 20)
    while y < 52 do
      local roof = chunk:material(x, y-1)
      if (roof == "rock" or roof == "soil") and chunk:material(x, y) == "air" then break end
      y = y + 1
    end
    local length = 0
    while y+length < 64 and chunk:material(x, y+length) == "air" do length = length + 1 end
    local h = math.min(length-12, 6 + roll(seed, 8+i, 16))
    if y < 52 and h >= 4 then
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

local function shuffle(items, seed)
  for i = #items, 2, -1 do
    local j = 1 + roll(seed, i, i)
    items[i], items[j] = items[j], items[i]
  end
end

local function cave(seed)
  local layers, openings = {}, {}
  local function fill(material, x, y, w, h)
    layers[#layers+1] = {kind="fill", x=x, y=y, width=w, height=h, material=material}
  end
  local function field(index, scale, threshold, material, ink, fade)
    layers[#layers+1] = {kind="caves", x=left, y=top, width=width, height=height,
                         seed=index, scale=scale, threshold=threshold,
                         material=material, ink=ink, fade=fade or 36}
  end
  fill("rock", left, top, width, height)
  field(20, 70, 125, "soil")
  field(21, 12, 48, "rock", "m")
  field(22, 22, 60, "sand")
  field(23, 46, 142, "rock", "v")
  field(23, 46, 122, "air")
  field(24, 17, 55, "air")

  for i, site in ipairs({{128, 132}, {480, 172}, {208, 386}}) do
    local x = site[1] + roll(seed, 3*i, 21) - 10
    local y = site[2] + roll(seed, 3*i+1, 17) - 8
    local w = 112 + roll(seed, 3*i+2, 24)
    local middle = x + math.floor(w/2)
    -- The reservoir seals the top of this lower chamber until its bed is cut.
    fill("air", middle-29, y+48, 58, 36)
    layers[#layers+1] = {kind="reservoir", x=x, y=y, width=w, height=64, seed=100+i,
                         lining="rock", ink="v", material="water", sand=6, sediment="sand"}
    openings[#openings+1] = {middle + roll(seed, 30+i, 15) - 7, y+48}
  end

  local hot_x = 572 + roll(seed, 40, 29) - 14
  local hot_y = 448 + roll(seed, 41, 17) - 8
  fill("rock", hot_x-42, hot_y-42, 84, 99)
  layers[#layers+1] = {kind="reservoir", x=hot_x-36, y=hot_y, width=72, height=48,
                       seed=120, lining="rock", ink="r", material="lava"}
  fill("air", hot_x-18, hot_y-35, 36, 10)
  fill("air", hot_x-18, hot_y-23, 36, 38)
  fill("coal", hot_x-12, hot_y-32, 24, 6)
  -- The cut rim opens the thin shelf above the lava so coal can spill through.
  openings[#openings+1] = {hot_x + roll(seed, 42, 9) - 4, hot_y+6}

  layers[#layers+1] = {kind="lua", x=left, y=top, width=width, height=height, generate=vines}
  fill("air", center-25, floor_y-42, 50, 42)
  fill("rock", center-25, floor_y, 50, 18)
  local caps = asset.image(texture.rows({
    "....YYYY.....", "...Yahaaa....", "..aahaaYao...", ".aYaaaaooo...", ".oRoRRoRoR...",
    "....stp......", "....stp...hh.", ".hh..tp..aYao", "aYao.tp..RRRR", "RRRR.st...tp.",
    "..pt.stp.pt..", "...pstsppp...",
  }, "."))
  local mushrooms = asset.prop {image=caps, mask=caps, material="wood", layer="background",
                                pivot="bottom_center", anchor="bottom"}
  layers[#layers+1] = {kind="scatter", x=left, y=top, width=width, height=height,
                       seed=40, chance=80, prop=mushrooms}
  world.map_generator(layers)
  return openings
end

local function disk()
  local rows = {}
  for y = -radius, radius do
    local half = math.floor(math.sqrt(radius*radius - y*y))
    local pad = string.rep("\0", radius - half)
    rows[#rows+1] = pad .. string.rep("\1", 2*half + 1) .. pad
  end
  return table.concat(rows)
end

function game.on_world(seed)
  world.layout = {initial={left, top, width, height}}
  local dark = string.char(texture.index(0x101426))
  local backdrop = texture.add("cave", dark:rep(240*240), 240, 240)
  for i = 1, 18 do texture.binding.sky[i] = backdrop end
  local openings = cave(rng.seed_word(seed, 0))
  local trace_seed = rng.seed_word(seed, 1)
  local targets = {}
  -- Jitter one cut per patch, then shuffle to spread activity around the cave.
  for y = top+48, top+height-48, 48 do
    for x = left+48, left+width-48, 48 do
      local sample = rng.seed_xy(trace_seed, x, y)
      local tx, ty = x+roll(sample, 0, 29)-14, y+roll(sample, 1, 29)-14
      if math.abs(tx-center) > radius+25 or ty < floor_y-42-radius or ty >= floor_y+18+radius then
        targets[#targets+1] = {tx, ty}
      end
    end
  end
  shuffle(targets, trace_seed)
  shuffle(openings, rng.seed_word(trace_seed, 0))
  for i, point in ipairs(openings) do table.insert(targets, 4*i, point) end
  local options = {mask=disk()}

  function game.on_start()
    world.add_active_zone(left, top, width, height)
    world.place_player(0, center-3, floor_y-10)
  end

  function game.on_tick(tick)
    local step = tonumber(tick) - 13
    local target = step >= 0 and step%3 == 0 and targets[1+step/3]
    if not target then
      world.input[0] = {}
      return
    end
    world.input[0] = {op="custom", x=target[1], y=target[2], radius=radius}
    local input = world.input[0]
    world.cut_into_prop(input.x-radius, input.y-radius, size, size, options)
  end
end

function window.on_event(e)
  return e.kind == "key_down" and e.key == "Escape"
end

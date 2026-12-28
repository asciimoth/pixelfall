game.name = "Survey expedition"
game.seed = 57017
game.rules_version = "1"

world.define_materials {
  prop="wood",
  materials={
    {name="rock", type="solid", color=0x495773},
    {name="soil", type="solid", color=0x79543f, pattern="brick"},
    {name="wood", type="solid", color=0xbc8053, pattern="plank", float=true},
    {name="sand", type="powder", color=0xdfb379},
    {name="water", type="liquid", color=0x2286b8, surface=0x8be2fa, alpha=180, quench=true},
  },
}

local depot = 384
local west, east = -1480, 2232
local altitude = 344

function game.on_world(seed)
  world.layout = {initial={0, 128, 768, 576}}
  local pixels = asset.image(texture.rows({"....Y....", "...YYY...", "..gooog..", ".vvooovv.",
                                            "vvovvovvv", "...woo...", "...woo..."}, "."))
  local tree = asset.prop {image=pixels, mask=pixels, width=24, height=27, anchor="bottom",
                           pivot="bottom_center", layer="background"}
  local crate = asset.prop {width=10, height=10}
  local layers = {
    {kind="landscape", surface=463, scale=144, amplitude=45, material="soil"},
    {kind="landscape", surface=540, scale=127, amplitude=31, material="rock", ink="D"},
    {kind="caves", y=495, height=216, scale=23, threshold=54, seed=5, material="sand", fade=28},
    {kind="caves", y=492, height=350, scale=57, threshold=131, seed=6, material="rock", ink="v", fade=54},
    {kind="caves", y=492, height=350, scale=57, threshold=116, seed=6, fade=54},
    {kind="caves", y=545, height=278, scale=21, threshold=54, seed=7, fade=54},
  }
  local function landmark(x, i)
    -- Travel gates share a wooden deck above a local reservoir and trailhead.
    local y = 443 + rng.random_int(seed, i, 18)
    layers[#layers+1] = {kind="reservoir", x=x-32, y=y, width=146, height=72, seed=90+i,
                         lining="rock", material="water", sand=5, sediment="sand"}
    layers[#layers+1] = {kind="fill", x=x-25, y=y-45, width=104, height=6, material="wood"}
    layers[#layers+1] = {kind="fill", x=x-6, y=y-39, width=6, height=44, material="wood"}
    local function supplies(chunk, left, top)
      chunk:spawn(crate, x-left, y-51-top)
    end
    layers[#layers+1] = {kind="lua", x=x, y=y-51, width=1, height=1, generate=supplies}
  end
  for i, x in ipairs({depot, west, east, west-256, east+256}) do landmark(x, i) end
  layers[#layers+1] = {kind="scatter", y=408, height=112, seed=8, chance=80, prop=tree}
  world.map_generator(layers)

  function game.on_start()
    for _, p in ipairs(world.players()) do
      world.place_player(p.slot, depot+p.slot*18, altitude)
      world.input[p.slot] = {op="toggle_flight"}
    end
  end

  function game.on_tick(tick)
    local step = tonumber(tick)
    if step == 1 then return end
    local players = world.players()
    for _, p in ipairs(players) do
      local route = p.slot > 0 and p.slot or (#players == 1 and 1 or 0)
      local outward = (step >= 100 and step < 300) or (step >= 400 and step < 548)
      if route > 0 and (step == 100 or step == 400) then
        world.place_player(p.slot, route == 1 and west or east, altitude)
      elseif step == 300 or step == 548 then
        world.place_player(p.slot, depot+p.slot*18, altitude)
      end
      local sample = {left=outward and route == 1, right=outward and route == 2, hide_cursor=true}
      if outward and route > 0 and step%31 == 0 and p.x then
        -- Clear a small sample in the hillside below the surveyor.
        sample.op, sample.radius = "cut", 12
        sample.x, sample.y = math.floor(p.x), 468
      end
      world.input[p.slot] = sample
    end
  end
end

function window.on_event(e)
  return e.kind == "key_down" and e.key == "Escape"
end

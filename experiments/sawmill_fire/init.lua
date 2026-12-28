game.name = "Sawmill fire"
game.seed = 57017
game.rules_version = "1"
window.camera.x, window.camera.y = 384, 364

world.define_materials {
  prop="wood", flame="fire", vapor="steam",
  materials={
    {name="rock", type="solid", color=0x52566e, pattern="brick"},
    {name="wood", type="solid", color=0xac714c, pattern="plank", burn="fire",
     one_in=10, detach_min_pixels=12},
    {name="coal", type="powder", color=0x343045, burn="embers", one_in=6},
    {name="oil", type="liquid", color=0x98643d, density=80, burn="fire", one_in=7},
    {name="water", type="liquid", color=0x238dc7, surface=0x8bd4e9, alpha=195, quench=true},
    {name="embers", type="powder", color=0xf79136, hot=true, lifetime=100, expire="fire"},
    {name="fire", type="gas", color=0xf95730, hot=true, lifetime=70, expire="smoke"},
    {name="smoke", type="gas", color=0x6c6280, alpha=145, lifetime=95, expire="air"},
    {name="steam", type="gas", color=0xc3dae4, alpha=150, lifetime=60, expire="air"},
  },
  reactions={{source="embers", target="water", self="coal", other="steam"}},
}

function game.on_world(seed)
  world.layout = {initial={0, 128, 768, 448}}
  local layers = {}
  local function fill(material, x, y, w, h)
    layers[#layers+1] = {kind="fill", material=material, x=x, y=y, width=w, height=h}
  end

  fill("rock", 48, 516, 672, 48)
  -- The platforms tie three mills together. Their only anchors are the stone
  -- foundations under the timber posts, so fire can collapse whole floors.
  local mills = {96, 294, 492}
  for i, x in ipairs(mills) do
    local roof = 306 + rng.random_int(seed, i, 17)
    fill("rock", x, 500, 14, 16)
    fill("rock", x+142, 500, 14, 16)
    fill("wood", x+2, roof+25, 9, 475-roof)
    fill("wood", x+145, roof+25, 9, 475-roof)
    fill("wood", x+1, 434, 154, 7)
    fill("wood", x+1, 374, 154, 7)
    for step = 0, 12 do
      fill("wood", x+6*step, roof+24-2*step, 8, 5)
      fill("wood", x+148-6*step, roof+24-2*step, 8, 5)
    end

    -- A stone trough holds the fuel beside each foundation.
    fill("rock", x+11, 508, 39, 8)
    fill("rock", x+47, 493, 3, 15)
    fill("oil", x+11, 501, 36, 7)
    fill("coal", x+12, 493, 18, 8)
  end
  fill("wood", 250, 434, 46, 7)
  fill("wood", 448, 434, 46, 7)

  -- Firefighting cistern above the mill race. The operator can breach its bed.
  fill("rock", 302, 232, 5, 45)
  fill("rock", 455, 232, 5, 45)
  fill("rock", 302, 266, 158, 11)
  fill("water", 307, 239, 148, 27)
  fill("rock", 351, 192, 65, 8)
  world.map_generator(layers)

  local lumber = asset.prop {width=22, height=9}
  local bin = asset.prop {width=12, height=15, liquid="oil", volume=90}
  world.damage_sources.props = {"burn", "impact"}
  world.damage_handlers.props = "carve"

  function game.on_start()
    world.add_active_zone(0, 128, 768, 448)
    world.place_player(0, 380, 182)
    for _, x in ipairs(mills) do
      for i = 0, 4 do
        world.spawn(lumber, x+26+26*i, 365)
        world.spawn(lumber, x+26+26*i, 425)
        world.spawn(bin, x+26+26*i, 484)
      end
    end
  end

  local ignitions = {[16]=118, [36]=245, [65]=516, [88]=640, [112]=317, [132]=442}
  function game.on_tick(tick)
    local step = tonumber(tick)
    if ignitions[step] then
      world.input[0] = {op="ignite", tap=true, x=ignitions[step], y=495, radius=9}
    elseif step == 255 then
      world.input[0] = {op="custom", x=380, y=269, radius=27}
      world.cut(380, 269, 27)
    else
      world.input[0] = {}
    end
  end
end

function window.on_event(e)
  return e.kind == "key_down" and e.key == "Escape"
end

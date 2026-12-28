game.name = "Freight yard"
game.seed = 57017
game.rules_version = "1"
window.camera.x, window.camera.y = 384, 407

world.define_materials {
  prop="wood", tags={"slippery", "wash"},
  materials={
    {name="rock", type="solid", color=0x45495c, pattern="brick"},
    {name="steel", type="solid", color=0x969eae, hardness=8},
    {name="wood", type="solid", color=0xb6874a, pattern="plank", hardness=3},
    {name="ice", type="solid", color=0x92c9e0, tags={"slippery"}},
    {name="glass", type="solid", color=0x94ad8f, crack=5,
     shard_material="grit", shard_min_pixels=10},
    {name="grit", type="powder", color=0xab9e80},
    {name="oil", type="liquid", color=0x875a3d, density=80, tags={"slippery"}},
    {name="water", type="liquid", color=0x287ead, alpha=175, tags={"wash"}},
  },
}

local left, top, width, height = 0, 192, 768, 384
local floor_y, first_bay, spacing = 429, 90, 118
local shift_ticks = 114

function game.on_world(seed)
  world.layout = {initial={left, top, width, height}}
  local layers = {}
  local function fill(material, x, y, w, h)
    layers[#layers+1] = {kind="fill", material=material, x=x, y=y, width=w, height=h}
  end
  fill("rock", 48, floor_y, 672, 112)
  fill("rock", 48, 371, 16, 58)
  fill("rock", 704, 371, 16, 58)
  fill("rock", 64, 341, 640, 5)
  for slot = 0, 4 do
    local x = first_bay + slot*spacing
    fill("ice", x-17, floor_y, 67, 5)
    fill("steel", x+79, floor_y-9, 5, 9)
    fill("air", x+49, floor_y, 25, 8)
    fill(slot%2 == 0 and "water" or "oil", x+49, floor_y+3, 25, 5)
  end
  world.map_generator(layers)

  -- The two seven-cell wheels fit beneath the loading bed.
  local chassis = asset.image(texture.rows({
    "S.........................S",
    "S.........................S",
    "S.........................S",
    "SSSSSSSSSSSSSSSSSSSSSSSSSSS",
    "....SSS.............SSS....",
    "...SSSSS...........SSSSS...",
    "..SSSSSSS.........SSSSSSS..",
    "..SSSSSSS.........SSSSSSS..",
    "...SSSSS...........SSSSS...",
    "...SSSSS...........SSSSS...",
    "....SSS.............SSS....",
  }, "."))
  local trolley = asset.prop {image=chassis, mask=chassis, material="steel",
                              roller_diameter=7, damage_group=1}
  local jug_mask = asset.image(texture.rows({
    "...VVV...", "...V.V...", "..V...V..", ".V.....V.", "V.......V",
    "V.......V", "V.......V", ".VVVVVVV.",
  }, "."))
  local jugs = {}
  for _, liquid in ipairs({"oil", "water"}) do
    jugs[#jugs+1] = asset.prop {image=jug_mask, mask=jug_mask, material="glass",
                               width=9, height=12, liquid=liquid, volume=32,
                               cavity=true, damage_group=2}
  end
  local crate = asset.prop {width=12, height=10}
  world.damage_sources.props = "impact"
  world.damage_handlers.props = "carve"

  local carts, anchors = {}, {}

  function game.on_start()
    world.add_active_zone(left, top, width, height)
    for _, p in ipairs(world.players()) do
      world.place_player(p.slot, first_bay + p.slot*spacing - 22, floor_y-10)
    end
    -- Incoming freight surrounds each lane's working trolley.
    for slot = 0, 4 do
      local x = first_bay + slot*spacing
      for i = 0, 5 do
        local h = rng.random_int(seed, 6*slot+i, 7)
        world.spawn(jugs[1+i%2], x+35+i*8, floor_y-22-h-10*(i%2))
      end
      world.spawn(crate, x+88, floor_y-6)
      world.spawn(crate, x+90, floor_y-17)
    end
  end

  function game.on_tick(tick)
    local step = tonumber(tick)
    local phase = (step-16)%shift_ticks
    if step < 16 or step > 470 then return end

    if phase == 24 then
      for _, cart in ipairs(world.props{group=1}) do
        if cart.instance and cart.enabled then
          -- Grip the chassis just above the wheels.
          local u, v = cart.width/2, 3.5
          anchors[cart.instance] = {
            math.floor(cart.x+u*cart.cosine-v*cart.sine),
            math.floor(cart.y+u*cart.sine+v*cart.cosine),
          }
        end
      end
    end
    for _, p in ipairs(world.players()) do
      local x = first_bay + p.slot*spacing
      local input = {}
      if phase == 0 then
        if carts[p.slot] then
          world.destroy(carts[p.slot])
          anchors[carts[p.slot]] = nil
        end
        carts[p.slot] = world.spawn(trolley, x, floor_y-9)
      elseif phase == 10 then
        world.spawn(jugs[1+(p.slot+math.floor((step-16)/shift_ticks))%2], x, floor_y-24)
      elseif phase == 24 then
        local anchor = anchors[carts[p.slot]]
        if anchor then input = {op="grab", x=anchor[1], y=anchor[2]} end
      elseif phase >= 25 and phase <= 52 then
        local anchor = anchors[carts[p.slot]]
        if anchor then
          input = {op="drag", x=anchor[1]+2*(phase-24), y=anchor[2], right=true}
        end
      elseif phase == 53 then
        input = {op="toss", x=x+80, y=floor_y-8, right=true}
      elseif phase < 69 and phase > 53 then
        input.right = true
      elseif phase == 69 then
        input = {op="jump", right=true}
      elseif phase > 77 then
        input.left = p.x and p.x > x-22 or false
      end
      world.input[p.slot] = input
    end
  end
end

function window.on_event(e)
  return e.kind == "key_down" and e.key == "Escape"
end

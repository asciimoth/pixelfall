game.name = "Quarry blasts"
game.seed = 57017
game.rules_version = "1"
window.camera.x, window.camera.y = 384, 410

world.define_materials {
  prop="rock",
  materials={
    {name="rock", type="solid", color=0x54617a, pattern="brick", hardness=2,
     crack=3, shard_material="gravel", shard_min_pixels=10},
    {name="ore", type="solid", color=0x8a7c65, pattern="brick", hardness=2,
     crack=4, shard_material="gravel", shard_min_pixels=10, detach_min_pixels=20},
    {name="gravel", type="powder", color=0xbc9e76},
    {name="steel", type="solid", color=0x8899a1, hardness=4, deform=true},
    {name="wood", type="solid", color=0xa76f42, float=true},
    {name="water", type="liquid", color=0x217ea3, surface=0x81bdd4, alpha=176},
  },
}

function game.on_world(seed)
  world.layout = {initial={0, 128, 768, 512}}
  local layers = {}
  local function fill(material, x, y, w, h)
    layers[#layers+1] = {kind="fill", material=material, x=x, y=y, width=w, height=h}
  end

  local benches = {284, 393, 502}
  local holes = {146, 302, 458, 614}
  fill("rock", 48, 526, 672, 50)
  fill("rock", 48, 576, 16, 44)
  fill("rock", 704, 576, 16, 44)
  fill("rock", 48, 620, 672, 20)
  fill("water", 64, 590, 640, 30)
  fill("rock", 64, 443, 51, 17)
  fill("rock", 652, 344, 60, 16)
  fill("rock", 57, 220, 60, 18)

  for row, y in ipairs(benches) do
    -- The ore shelf spans stone piers. Spoil drops from one working level to the next.
    fill("ore", 96, y, 568, 18)
    for x = 97, 650, 78 do
      fill("rock", x, y+17, 16, row == #benches and 10 or 93)
    end
    for i, x in ipairs(holes) do
      local h = 4 + rng.random_int(seed, row*8+i, 7)
      fill("gravel", x-23, y-h, 46, h)
      fill("ore", x-32, y-8, 7, 8)
      fill("ore", x+25, y-8, 7, 8)
    end
  end
  world.map_generator(layers)

  local round = asset.image(texture.rows({
    "...rrrr...", ".rrrrrrrr.", "rrrrrrrrrr", "rrrrYrrrrr", "rrrYYrrrrr",
    "rrrrrrrrrr", "rrrrrrrrrr", ".rrrrrrrr.", "...rrrr...",
  }, "."))
  local charge = asset.prop {image=round, mask=round, width=10, height=10, collider="circle",
                             fuse=40, radius=24, reach=75, cut={radius=46, shards=5}}
  local chute_mask = asset.image(texture.rows({
    "S........S", "S........S", "SS......SS", ".SS....SS.", "..SSSSSS..",
  }, "."))
  local chute = asset.prop {image=chute_mask, mask=chute_mask, material="steel",
                            width=25, height=13}
  local cart = asset.prop {material="wood", width=15, height=10, liquid="water", volume=120}
  world.damage_sources.props = {"blast", "impact"}
  world.damage_handlers.props = "carve"

  function game.on_start()
    world.add_active_zone(0, 128, 768, 512)
    world.place_player(0, 73, 210)
    for _, y in ipairs(benches) do
      for _, x in ipairs(holes) do
        world.spawn(chute, x-17, y-17)
        world.spawn(cart, x+18, y-17)
      end
    end
  end

  function game.on_tick(tick)
    local step = tonumber(tick) - 25
    if step < 0 then return end
    -- Clear the lower benches first so spoil from the upper cuts can fall through.
    local y = benches[#benches - math.floor(step/125)]
    local phase = step%125
    if not y or (phase ~= 0 and phase ~= 54) then return end
    local first = phase == 0 and 1 or 2
    for i = first, #holes, 2 do
      world.spawn(charge, holes[i], y-38)
    end
  end
end

function window.on_event(e)
  return e.kind == "key_down" and e.key == "Escape"
end

game.name = "Floodworks"
game.seed = 57017
game.rules_version = "1"

world.define_materials {
  prop="wood",
  materials={
    {name="rock", type="solid", color=0x42536d, pattern="brick"},
    {name="steel", type="solid", color=0x899cb5},
    {name="wood", type="solid", color=0xb8764d, pattern="plank", float=true},
    {name="sand", type="powder", color=0xcfa665},
    {name="water", type="liquid", color=0x1683bc, surface=0x9cdeed, alpha=185, quench=true},
    {name="oil", type="liquid", color=0x8b683d, surface=0xd7ab59, density=80, random=false},
  },
}

function game.on_world(seed)
  world.layout = {initial={0, 128, 768, 448}}
  local layers = {}
  local function fill(material, x, y, w, h)
    layers[#layers+1] = {kind="fill", material=material, x=x, y=y, width=w, height=h}
  end

  -- A high reservoir and an oil settling pond drain into the same low harbor.
  fill("rock", 48, 216, 16, 340)
  fill("rock", 704, 276, 16, 280)
  fill("rock", 48, 530, 672, 26)
  fill("rock", 64, 390, 176, 146)
  fill("rock", 240, 430, 60, 106)
  fill("rock", 300, 462, 67, 74)
  fill("rock", 549, 441, 155, 95)
  fill("rock", 511, 480, 38, 56)
  fill("water", 64, 274, 164, 104)
  fill("sand", 64, 378, 164, 12)
  fill("water", 369, 502, 142, 28)
  fill("oil", 549, 351, 155, 82)
  fill("sand", 549, 433, 155, 8)
  fill("steel", 228, 234, 12, 156)
  fill("steel", 356, 392, 12, 70)
  fill("steel", 537, 310, 12, 132)

  -- Staggered breakwaters, mooring piers and raised access to the gates.
  fill("rock", 400, 514, 12, 16)
  fill("rock", 462, 504, 12, 26)
  fill("wood", 305, 372, 111, 10)
  fill("wood", 327, 382, 5, 35)
  fill("wood", 397, 382, 5, 35)
  fill("wood", 585, 325, 119, 6)
  fill("steel", 354, 355, 14, 17)
  world.map_generator(layers)

  local hull = asset.image(texture.rows({"....ooNN....", "..oooNNmoo..", "oooooooooooo",
                                          ".wwwwwwwwww.", "...wwwwww..."}, "."))
  local boat = asset.prop {image=hull, mask=hull, width=32, height=12}
  local crate = asset.prop {width=9, height=9}
  local jitter = rng.seed_word(seed, 0)
  local gates = {[20]={234, 375}, [105]={362, 449}, [185]={543, 425}}

  function game.on_start()
    world.add_active_zone(0, 128, 768, 448)
    world.place_player(0, 379, 362)
    for i = 0, 2 do world.spawn(boat, 395+42*i, 481-4*(i%2)) end
    for i = 0, 11 do
      world.spawn(crate, 76+12*i, 261-rng.random_int(jitter, i, 5))
      world.spawn(crate, 560+12*i, 340-rng.random_int(jitter, i+12, 5))
    end
  end

  function game.on_tick(tick)
    local gate = gates[tonumber(tick)]
    if gate then
      world.input[0] = {op="custom", x=gate[1], y=gate[2], radius=24}
      world.cut(gate[1], gate[2], 24)
    else
      world.input[0] = {}
    end
  end
end

function window.on_event(e)
  return e.kind == "key_down" and e.key == "Escape"
end

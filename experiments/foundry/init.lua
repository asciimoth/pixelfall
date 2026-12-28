game.name = "Foundry"
game.seed = 57017
game.rules_version = "1"
window.camera.x, window.camera.y = 384, 385

world.define_materials {
  prop="steel", vapor="steam",
  materials={
    {name="rock", type="solid", color=0x44495c, pattern="brick"},
    {name="steel", type="solid", color=0x8b9daf, conduct=true, melt="molten_steel"},
    {name="molten_steel", type="liquid", color=0xffd878, density=180,
     conduct=true, cool="steel", random=false},
    {name="lava", type="liquid", color=0xff6b26, density=180, hot=true, random=false},
    {name="water", type="liquid", color=0x258bbe, alpha=175, quench=true},
    {name="steam", type="gas", color=0xc9dce1, alpha=140, lifetime=100, expire="air"},
  },
  reactions={{source="lava", target="water", self="rock", other="steam"}},
}

local left, top, width, height = 0, 192, 768, 384
local furnaces = {82, 296, 510}
local grate_y = 409

function game.on_world(seed)
  world.layout = {initial={left, top, width, height}}
  local layers = {}
  local function fill(material, x, y, w, h)
    layers[#layers+1] = {kind="fill", material=material, x=x, y=y, width=w, height=h}
  end
  fill("rock", 48, 481, 672, 30)
  fill("rock", 345, 261, 76, 8)
  for _, x in ipairs(furnaces) do
    fill("rock", x, 380, 8, 101)
    fill("rock", x+172, 380, 8, 101)
    fill("lava", x+8, grate_y+5, 164, 67)
    fill("steel", x+8, grate_y, 164, 5)
    -- Quench tanks hang above the work. A cut in each drain releases its batch.
    fill("rock", x+28, 294, 6, 50)
    fill("rock", x+146, 294, 6, 50)
    fill("rock", x+28, 338, 124, 6)
    fill("water", x+34, 303, 112, 35)
  end
  world.map_generator(layers)

  local mask = asset.image(texture.rows({
    "SS.......SS", "SS.......SS", "SSSSSSSSSSS", "SSSSSSSSSSS", ".SSSSSSSSS.",
  }, "."))
  local mold = asset.prop {image=mask, mask=mask, width=13, height=9, damage_group=1}
  local shell_before, shell_after, molten, steam = 0, 0, 0, 0

  local function shell_pixels()
    local total = 0
    for _, p in ipairs(world.props{group=1}) do total = total + p.pixels end
    return total
  end

  local function sample(name)
    return assert(world.count_material(name, left+64, top+64, width-128, height-128))
  end

  function game.on_start()
    world.add_active_zone(left, top, width, height)
    world.place_player(0, 381, 251)
    for i, x in ipairs(furnaces) do
      for j = 0, 10 do
        local offset = rng.random_int(seed, 11*i+j, 6)
        world.spawn(mold, x+17+14*j, grate_y-11-offset)
        world.spawn(mold, x+17+14*j, grate_y-24-offset)
      end
    end
  end

  function game.on_tick(tick)
    local step = tonumber(tick)
    if step == 25 then shell_before = shell_pixels() end
    if step == 90 or step == 180 or step == 270 then
      molten = math.max(molten, sample("molten_steel"))
    end
    if step == 270 then shell_after = shell_pixels() end
    if step == 320 or step == 380 or step == 440 then
      steam = math.max(steam, sample("steam"))
    end
    if step == 480 then
      print(string.format("Foundry   sampled_molten=%d   sampled_steam=%d   shell_pixels_lost=%d",
                          molten, steam, shell_before-shell_after))
      assert(molten >= 100 and steam >= 100 and shell_before-shell_after >= 100,
             "The foundry missed its melting or quenching workload")
    end

    local input = {}
    if step >= 95 and step < 245 then
      -- Sweep a heating tool across consecutive loads while the lava heats the grates below.
      local section = math.floor((step-95)/50)
      input = {op="heat", x=furnaces[1+section]+29+2*((step-95)%50), y=grate_y-5, radius=31}
    elseif step == 280 or step == 340 or step == 400 then
      local x = furnaces[1 + (step-280)/60]+90
      input = {op="custom", x=x, y=341}
      world.cut(x, 341, 24)
    end
    world.input[0] = input
  end
end

function window.on_event(e)
  return e.kind == "key_down" and e.key == "Escape"
end

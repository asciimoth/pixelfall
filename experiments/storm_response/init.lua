game.name = "Storm response"
game.seed = 57017
game.rules_version = "1"
window.camera.x, window.camera.y = 384, 407

world.define_materials {
  prop="wood",
  materials={
    {name="rock", type="solid", color=0x4c586e, pattern="brick"},
    {name="steel", type="solid", color=0x95a3ab},
    {name="wood", type="solid", color=0xb1814e, pattern="plank", float=true},
    {name="silt", type="powder", color=0xb69364},
    {name="water", type="liquid", color=0x237dad, alpha=180},
  },
}

local stations = {384, -5632, -2816, 3968, 6656}
local deck, gate = 391, 447

function game.on_world(seed)
  world.layout = {initial={0, 192, 768, 448}}
  local layers = {}
  local function fill(material, x, y, w, h)
    layers[#layers+1] = {kind="fill", material=material, x=x, y=y, width=w, height=h}
  end
  for i, x in ipairs(stations) do
    local level = 399 + rng.random_int(seed, i, 10)
    fill("rock", x-92, 385, 8, 159)
    fill("rock", x+84, 385, 8, 159)
    fill("rock", x-92, 544, 184, 16)
    fill("water", x-84, level, 82, 470-level)
    fill("silt", x-84, 470, 82, 14)
    fill("rock", x-84, 484, 82, 60)
    fill("steel", x-2, 390, 4, 102)
    fill("rock", x+38, 509, 46, 6)
    fill("water", x+2, 527, 82, 17)
    fill("rock", x-16, deck, 48, 6)
  end
  world.map_generator(layers)

  local ramp = asset.image(texture.rows({
    "w........w", "w........w", "ww......ww", ".wwwwwwww.",
  }, "."))
  local boom = asset.prop {image=ramp, mask=ramp, width=22, height=10, damage_group=1}
  local rail = asset.prop {material="steel", width=20, height=6, spin=true}
  local deployed = {}
  local frozen, restored = 0, 0

  local function place(p, x)
    world.place_player(p.slot, x+2+(p.slot-2)*7, deck-10)
  end

  function game.on_start()
    for _, p in ipairs(world.players()) do place(p, stations[1]) end
  end

  local function stock(x)
    local id = world.spawn(boom, x+22, 467)
    for i = 0, 3 do
      world.spawn(boom, x+16+18*i, 482-13*(i%2))
      world.spawn(rail, x+16+18*i, 419-13*(i%2))
    end
    return id
  end

  function game.on_tick(tick)
    local step = tonumber(tick)
    local players = world.players()
    for _, p in ipairs(players) do
      local x = stations[p.slot+1]
      if step == 90 or step == 305 then
        if p.slot > 0 then place(p, x) end
      elseif step == 225 or step == 484 then
        place(p, stations[1])
      end
      -- The first dispatch clears the flood gate. The second removes the sill
      -- and adds another layer of runoff while the original booms are still present.
      if (p.slot == 0 and step == 35) or step == 115 then
        deployed[p.slot] = stock(x)
      elseif (p.slot == 0 and step == 44) or step == 124 then
        world.cut(x, gate, 18)
      elseif step == 166 or step == 348 then
        stock(x)
        world.cut(x, gate+31, 17)
      end
      local responding = (step >= 116 and step < 225) or (step >= 331 and step < 484)
      if responding and step%3 == 0 then
        -- Divert runoff into the cleared gate and add spoil from the bank crews.
        local cx = x-48+math.floor((step%75)/3)
        world.spawn_material("water", cx, 417, 10)
        world.spawn_material("silt", x+18+(step%36), 451, 5)
      end
      local input = {hide_cursor=true}
      if responding and p.x then
        local target = step%80 < 40 and x-8 or x+18
        input.left, input.right = p.x > target+2, p.x < target-2
      end
      world.input[p.slot] = input
    end

    if #players > 1 and (step == 255 or step == 340) then
      local booms = {}
      for _, p in ipairs(world.props{group=1}) do if p.instance then booms[p.instance] = p end end
      for slot = 1, #players-1 do
        local x = stations[slot+1]
        local boom_piece = booms[deployed[slot]]
        local gate_cell = world.cell(x, gate)
        assert(gate_cell and gate_cell ~= "steel", "A flood gate edit was lost")
        if step == 255 and boom_piece and boom_piece.frozen then frozen = frozen + 1 end
        if step == 340 and boom_piece and boom_piece.enabled and not boom_piece.frozen then
          restored = restored + 1
        end
      end
    end
    if step == 530 and #players > 1 then
      print(string.format("Storm response   frozen_booms=%d   recovered_booms=%d",
                          frozen, restored))
      assert(frozen == #players-1 and restored == frozen, "The outposts did not freeze and resume")
    end
  end
end

function window.on_event(e)
  return e.kind == "key_down" and e.key == "Escape"
end

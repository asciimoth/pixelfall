game.name = "Salvage docks"
game.seed = 57017
game.rules_version = "1"
window.camera.x, window.camera.y = 384, 424

world.define_materials {
  prop="wood",
  materials={
    {name="rock", type="solid", color=0x495269, pattern="brick"},
    {name="wood", type="solid", color=0xb98655, pattern="plank", float=true},
    {name="steel", type="solid", color=0x9baeb9},
    {name="silt", type="powder", color=0x9d805f},
    {name="water", type="liquid", color=0x2278aa, alpha=175},
    {name="oil", type="liquid", color=0x967346, alpha=160, density=80, random=false},
    {name="dye", type="liquid", color=0xbb4c73, density=140},
  },
}

local docks = {80, 294, 508}
local surface = 421

function game.on_world(seed)
  world.layout = {initial={0, 192, 768, 448}}
  local layers = {}
  local function fill(material, x, y, w, h)
    layers[#layers+1] = {kind="fill", material=material, x=x, y=y, width=w, height=h}
  end
  for _, x in ipairs(docks) do
    fill("rock", x-8, 385, 8, 160)
    fill("rock", x+180, 385, 8, 160)
    fill("rock", x-8, 537, 196, 18)
    fill("silt", x, 520, 180, 17)
    fill("water", x, surface, 180, 99)
    fill("oil", x, surface-12, 180, 12)
    fill("rock", x+130, 479, 50, 8)
    fill("wood", x, 397, 36, 7)
    fill("wood", x+152, 397, 28, 7)
  end
  world.map_generator(layers)

  local shell = asset.image(texture.rows({
    "..SSSSSS..", ".SS....SS.", "SS......SS", "SS......SS",
    "SS......SS", "SS......SS", "SS......SS", ".SS....SS.", "..SSSSSS..",
  }, "."))
  local cask = asset.prop {image=shell, mask=shell, width=20, height=18, material="steel",
                           liquid="dye", volume=120, cavity=true, damage_group=1}
  local hull = asset.image(texture.rows({
    "ww..........ww", "ww..........ww", ".ww........ww.",
    ".wwwwwwwwwwww.", "..wwwwwwwwww..",
  }, "."))
  local punt = asset.prop {image=hull, mask=hull, width=29, height=12, damage_group=2}
  local recovered, drain_sizes = {}, {}
  local swim_ticks, loaded_casks, opened_casks = 0, 0, 0

  function game.on_start()
    world.add_active_zone(0, 192, 768, 448)
    for _, p in ipairs(world.players()) do
      local x = docks[1+p.slot]
      world.place_player(p.slot, x+20, 385)
    end
    for _, x in ipairs(docks) do
      for i = 0, 3 do world.spawn(punt, x+27+42*i, 390-5*(i%2)) end
    end
  end

  local function release_load(wave)
    for d, x in ipairs(docks) do
      for i = 0, 5 do
        local offset = rng.random_int(seed, 18*wave+6*d+i, 9)
        local cx = x+33+23*i
        world.spawn(cask, cx, 350-offset-22*(i%2))
      end
    end
  end

  function game.on_tick(tick)
    local step = tonumber(tick)
    local phase = (step-20)%150
    if step >= 20 and step <= 454 then
      if phase == 0 then release_load(math.floor((step-20)/150)) end
      for _, p in ipairs(world.players()) do
        if p.swimming then swim_ticks = swim_ticks + 1 end
        world.input[p.slot] = {right=phase < 75, left=phase >= 75,
                               down=phase < 48, up=phase >= 110, hide_cursor=true}
      end
      -- Winches draw the floating punts out of the drop lanes and back again.
      if phase >= 32 and phase < 115 then
        for _, boat in ipairs(world.props{group=2}) do
          local dock = math.floor((boat.x-50)/214)+1
          local x = docks[dock]
          if x then
            local target = x+(phase < 73 and 143 or 18)
            local fx = mathx.clamp(2*(target-boat.x)-8*boat.vx, -95, 95)
            world.apply_force(boat.ref, fx, 0)
          end
        end
      end
      if phase == 41 or phase == 61 or phase == 81 then
        for _, c in ipairs(world.props{group=1}) do
          if c.instance and recovered[c.instance] == nil and c.y >= surface and c.y < 515 then
            -- Sample the rotated interior. Dye exists only inside the casks at launch.
            local x = math.floor(c.x + 10*c.cosine - 11*c.sine)
            local y = math.floor(c.y + 10*c.sine + 11*c.cosine)
            if world.count_material("dye", x-1, y-1, 3, 3) >= 3 then
              recovered[c.instance] = true
              loaded_casks = loaded_casks + 1
            end
          end
        end
      elseif phase == 100 then
        -- Open recovered casks at the bottom of the dock while the punts are still moving.
        for _, c in ipairs(world.props{group=1}) do
          if c.instance and recovered[c.instance] == true then
            local x = math.floor(c.x+10*c.cosine-17*c.sine)
            local y = math.floor(c.y+10*c.sine+17*c.cosine)
            world.cut(x, y, 4)
            recovered[c.instance] = false
            drain_sizes[c.instance] = c.pixels
          end
        end
      elseif phase == 101 then
        for _, c in ipairs(world.props{group=1}) do
          local before = drain_sizes[c.instance]
          if before and c.pixels < before then opened_casks = opened_casks + 1 end
        end
        drain_sizes = {}
      end
    end
    if step == 490 then
      print(string.format("Salvage   submerged_loaded_casks=%d   breached_casks=%d"
                          .. "   swimmer_ticks=%d", loaded_casks, opened_casks, swim_ticks))
      assert(loaded_casks >= 18 and opened_casks >= 12 and swim_ticks >= 80,
             "The docks missed their cargo or diving workload")
    end
  end
end

function window.on_event(e)
  return e.kind == "key_down" and e.key == "Escape"
end

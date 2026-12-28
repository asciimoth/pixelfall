world.define_materials {
  prop="wood", flame="fire", vapor="smoke",
  tags={"wet","hot","player","slippery","wash"}, players={{tags={"player"}}},
  contacts={
    {source="#wet", player="player", effect="quench"},
    {source="#hot", player="player", effect="burn"},
  },
  materials={
    {name="rock", type="solid", color=0x495573},
    {name="wood", type="solid", color=0xbb663e, float=true, burn="fire", one_in=24},
    {name="sand", type="powder", color=0xffbb4d},
    {name="water", type="liquid", color=0x118adc, alpha=175, quench=true, tags={"wet","wash"}},
    {name="blood", type="liquid", color=0xba1236, alpha=218, quench=true, stain="K", edge="k", tags={"wet"}},
    {name="oil", type="liquid", color=0x78682b, density=80, burn="fuse", tags={"slippery"}},
    {name="fuse", type="explosive", color=0xfff4ae},
    {name="ember", type="source", color=0xff7530, hot=true, tags={"hot"}},
    {name="smoke", type="gas", color=0xb4b2bf, alpha=110, lifetime=30, expire="air"},
    {name="fire", type="gas", color=0xff492e, hot=true, lifetime=60, expire="smoke", tags={"hot"}},
  },
}

game.name = "Spillway"
window.camera.x, window.camera.y = 320, 512
window.margin_top = 24

local centers, bottom, capacity = {160, 320, 480}, 432, 1800
local function tank_at(x, y)
  if y < bottom - 31 or y > bottom then return end
  for i, cx in ipairs(centers) do
    if x >= cx - 32 and x < cx + 32 then return i end
  end
end

local function tank(liquid, ink)
  local panel = "Nm" .. ink:rep(12) .. "mN"
  local skin = asset.image(texture.rows {
    "NNNNNNNNNNNNNNNN",
    "NmmmmmmmmmmmmmmN",
    panel, panel, panel, panel,
    "NmmmmmmmmmmmmmmN",
    "NNNYYYYYYYYYYNNN",
  })
  local prop = asset.prop {
    image=skin, width=64, height=32, anchor="bottom", pivot="bottom_center",
    liquid=liquid, volume=capacity, damage_group=1,
  }
  skin:release()
  return prop
end

function game.on_world()
  game.rules_version = "spillway-1"
  local water, oil = tank("water", "M"), tank("oil", "b")
  local shelf = asset.prop {width=160, height=8, anchor="bottom", material="rock"}
  local wall = asset.prop {width=8, height=100, anchor="bottom", material="rock"}

  -- Run this guard before the native handler. Keep the two feet intact even
  -- when a drill straddles the seam between the gold strip and the casing.
  world.damage_handlers[{group=1}] = function(hit)
    local i = tank_at(hit.x, hit.y)
    return i ~= nil and hit.kind == "drill" and hit.y == bottom
      and hit.x >= centers[i] - 20 and hit.x < centers[i] + 20
  end
  world.damage_handlers.props = "carve"

  local function fill()
    -- Air clears terrain, including spilled liquid, but leaves the shelves.
    world.spawn_material("air", 320, 512, 330)
    for i, x in ipairs(centers) do
      world.spawn(i == 2 and oil or water, x, bottom)
      net.topic["level." .. i] = capacity
    end
  end

  function game.on_start()
    world.add_active_zone(0, 320, 640, 384)
    for _, x in ipairs(centers) do world.spawn(shelf, x, 652) end
    for _, x in ipairs({84, 556}) do world.spawn(wall, x, 598) end
    world.spawn(shelf, 180, 500)
    world.spawn(shelf, 460, 500)
    world.spawn(shelf, 320, 556)
    fill()
  end

  function game.on_tick()
    local tanks = {}
    for _, piece in ipairs(world.props{group=1}) do
      local i = tank_at(piece.x + 32, bottom)
      tanks[i] = piece
      local key = "level." .. i
      if net.topic[key] ~= piece.volume then net.topic[key] = piece.volume end
    end

    for _, p in ipairs(world.players()) do
      local press = p.input
      if press and press.op == "custom" then
        if press.down then
          for _, piece in ipairs(tanks) do world.destroy(piece.instance) end
          fill()
          return
        end
        local i = tank_at(press.x, press.y)
        if tanks[i] then
          -- Each hit asks the solver to remove one pixel. It handles the leak.
          for x = press.x - 5, press.x + 5 do
            world.damage(tanks[i].ref, {kind="drill", x=x, y=bottom})
          end
        end
      end
    end
  end
end

function window.on_event(e)
  if e.kind == "key_down" and e.key == "Escape" then return true end
  if not e.editable or e.pending >= 32 then return end
  if e.kind == "key_down" and e.key == "R" and not e.repeated then
    window.press {op="custom", down=true}
  elseif e.kind == "button_down" and e.button == 1 and e.in_view then
    local x, y = e.world_x, e.world_y
    if tank_at(x, y) then window.press {op="custom", x=x, y=y} end
  end
end

-- Client sample indices can skip. Wait for each deadline and the previous tap.
local outlet = 1
function window.on_sample(s)
  if not s.editable or not s.demo or s.pending > 0 then return end
  if centers[outlet] and s.step >= outlet * s.hz then
    window.press {op="custom", x=centers[outlet], y=bottom}
    outlet = outlet + 1
  end
end

function window.on_draw(f, ui)
  ui.rect(0, 0, f.width, f.top, 0x11182c)
  ui.text(12, 8, "SPILLWAY   Click tank to drill gold strip   R Refill", 0xffdb87)
  if f.connecting then return end
  local y = bottom - f.world_top + f.top
  local meter = math.max(y - 66, f.top + 2)
  for i, cx in ipairs(centers) do
    local x = cx - f.left
    local level = net.topic["level." .. i] or 0
    local label, color = "WATER", 0x72d8ff
    if i == 2 then label, color = "OIL", 0xffbd66 end
    ui.rect(x - 48, meter, 96, 26, 0x11182c)
    ui.text(x - 44, meter + 5, string.format("%-5s %5d", label, level), color)
    ui.rect(x - 44, meter + 17, math.floor(88 * level / capacity), 4, color)
  end
  if f.in_view and tank_at(f.world_x, f.world_y) then
    ui.rect(math.floor(f.x) - 5, y - 4, 11, 7, 0xffffff, true)
  end
end

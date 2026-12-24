game.name = "Spillway"
game.camera.x, game.camera.y = 320, 512
game.margin_top = 24

local centers, bottom, capacity = {160, 320, 480}, 432, 1800
local function tank_at(x, y)
  if y < bottom - 31 or y > bottom then return end
  for i, cx in ipairs(centers) do
    if x >= cx - 32 and x < cx + 32 then return i end
  end
end

local function tank(liquid, ink)
  local panel = "Nm" .. ink:rep(12) .. "mN"
  local skin = game.image(game.texture_rows {
    "NNNNNNNNNNNNNNNN",
    "NmmmmmmmmmmmmmmN",
    panel, panel, panel, panel,
    "NmmmmmmmmmmmmmmN",
    "NNNYYYYYYYYYYNNN",
  })
  local prop = game.prop {
    image=skin, width=64, height=32, anchor="bottom", pivot="bottom_center",
    liquid=liquid, volume=capacity, damage_group=1,
  }
  skin:release()
  return prop
end

function game.on_world()
  game.rules_version = "spillway-1"
  local water, oil = tank("water", "M"), tank("oil", "b")
  local shelf = game.prop {width=160, height=8, anchor="bottom", material="rock"}
  local wall = game.prop {width=8, height=100, anchor="bottom", material="rock"}

  -- Run this guard before the native handler. Keep the two feet intact even
  -- when a drill straddles the seam between the gold strip and the casing.
  game.damage_handlers[{group=1}] = function(hit)
    local i = tank_at(hit.x, hit.y)
    return i ~= nil and hit.kind == "drill" and hit.y == bottom
      and hit.x >= centers[i] - 20 and hit.x < centers[i] + 20
  end
  game.damage_handlers.props = "carve"

  local function fill()
    -- Air clears terrain, including spilled liquid, but leaves the shelves.
    game.spawn_material("air", 320, 512, 330)
    for i, x in ipairs(centers) do
      game.spawn(i == 2 and oil or water, x, bottom)
      game.topic["level." .. i] = capacity
    end
  end

  function game.on_start()
    game.add_active_zone(0, 320, 640, 384)
    for _, x in ipairs(centers) do game.spawn(shelf, x, 652) end
    for _, x in ipairs({84, 556}) do game.spawn(wall, x, 598) end
    game.spawn(shelf, 180, 500)
    game.spawn(shelf, 460, 500)
    game.spawn(shelf, 320, 556)
    fill()
  end

  function game.on_tick()
    local tanks = {}
    for _, piece in ipairs(game.props()) do
      if piece.damage_group == 1 then
        local i = tank_at(piece.x + 32, bottom)
        tanks[i] = piece
        local key = "level." .. i
        if game.topic[key] ~= piece.volume then game.topic[key] = piece.volume end
      end
    end

    for _, p in ipairs(game.players()) do
      local press = p.input
      if press and press.op == "custom" then
        if press.down then
          for _, piece in ipairs(tanks) do game.destroy(piece.instance) end
          fill()
          return
        end
        local i = tank_at(press.x, press.y)
        if tanks[i] then
          -- Each hit asks the solver to remove one pixel. It handles the leak.
          for x = press.x - 5, press.x + 5 do
            game.damage(tanks[i].ref, {kind="drill", x=x, y=bottom})
          end
        end
      end
    end
  end
end

function game.on_event(e)
  if e.kind == "key_down" and e.key == "Escape" then return true end
  if not e.editable or e.pending >= 32 then return end
  if e.kind == "key_down" and e.key == "R" and not e.repeated then
    game.press {op="custom", down=true}
  elseif e.kind == "button_down" and e.button == 1 and e.y >= e.top then
    local x, y = e.left + math.floor(e.x), e.world_top + math.floor(e.y) - e.top
    if tank_at(x, y) then game.press {op="custom", x=x, y=y} end
  end
end

-- Client sample indices can skip. Wait for each deadline and the previous tap.
local outlet = 1
function game.on_sample(s)
  if not s.editable or not s.demo or s.pending > 0 then return end
  if centers[outlet] and s.step >= outlet * s.hz then
    game.press {op="custom", x=centers[outlet], y=bottom}
    outlet = outlet + 1
  end
end

function game.on_draw(f, ui)
  ui.rect(0, 0, f.width, f.top, 0x11182c)
  ui.text(12, 8, "SPILLWAY   Click tank to drill gold strip   R Refill", 0xffdb87)
  if f.connecting then return end
  local y = bottom - f.world_top + f.top
  local meter = math.max(y - 66, f.top + 2)
  for i, cx in ipairs(centers) do
    local x = cx - f.left
    local level = game.topic["level." .. i] or 0
    local label, color = "WATER", 0x72d8ff
    if i == 2 then label, color = "OIL", 0xffbd66 end
    ui.rect(x - 48, meter, 96, 26, 0x11182c)
    ui.text(x - 44, meter + 5, string.format("%-5s %5d", label, level), color)
    ui.rect(x - 44, meter + 17, math.floor(88 * level / capacity), 4, color)
  end
  local x = math.floor(f.x)
  if tank_at(x + f.left, math.floor(f.y) - f.top + f.world_top) then
    ui.rect(x - 5, y - 4, 11, 7, 0xffffff, true)
  end
end

world.define_materials {
  prop="wood",
  materials={
    {name="rock", type="solid", color=0x495573},
    {name="wood", type="solid", color=0xbb663e, float=true},
  },
}

game.name = "Previews"
window.margin_top = 24
window.margin_bottom = 0
local box, radius = 64, 9
local painting = false

function game.on_world()
  local block = asset.prop {width=32, height=24}
  asset.bind_placement(box, block)
  function game.on_start()
    for x = 160, 480, 16 do world.spawn_material("rock", x, 610, 12) end
    world.spawn(block, 220, 560)
    world.spawn(block, 420, 560)
  end
end

function game.on_player_join(slot)
  if net.lobby.role == "host" then world.place_player(slot, 317, 571) end
end

function window.on_sample()
  return {}
end

function window.on_event(e)
  if e.kind == "key_down" and not e.repeated then
    if e.key == "Escape" then return true end
    if e.key == "Tab" then painting = not painting end
  end
  if not e.editable or e.kind ~= "button_down" or e.button ~= 1 or not e.in_view then return end
  local x, y = e.world_x, e.world_y
  if painting then
    window.press {op="paint", radius=radius, x=x, y=y}
  else
    window.press {op="place", prop=box, x=x, y=y}
  end
end

-- Preview only affects the displayed pixels. Pass the result to the overlay.
function window.on_preview(f, fx)
  if not f.in_view or f.slot < 0 then return end
  local x, y = math.floor(f.x), math.floor(f.y)
  if painting then
    fx.paint(x, y, radius)
  else
    f.blocked = fx.placement(x, y, box, false, 0xff7658, 0x832d42)
  end
end

function window.on_draw(f, ui)
  if f.connecting then return end
  local w, h = ui.size(box)
  local label = painting and "PAINT" or f.blocked and "BLOCKED" or "BOX " .. w .. "x" .. h
  local color = f.blocked and 0xff7658 or 0x58edc6
  ui.rect(0, 0, f.width, f.top, 0x10162c)
  ui.text(8, 8, label, color)
  ui.text(112, 8, "TAB Switch  Click Apply  ESC Exit", 0xc4d2e8)
  if not f.in_view or f.slot < 0 then return end
  local x, y = math.floor(f.x), math.floor(f.y)
  ui.push_clip(0, f.top, f.width, f.height)
  if painting then
    ui.ring(x, y, radius, color)
  else
    ui.outline(x, y, box, false, color, 0x10162c)
  end
  ui.pop_clip()
end

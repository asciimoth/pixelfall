world.define_materials {
  prop="wood",
  materials={
    {name="rock", type="solid", color=0x495573},
    {name="wood", type="solid", color=0xbb663e, float=true},
  },
}

game.name = "Salvage"
window.camera.x, window.camera.y = 320, 512
window.margin_top = 24
window.frame_details = true

local cargo = {92, 132, 172}
local bay_x, bay_y = 504, 588

-- The origin of a rotated prop is its original top left. Rotate the offset
-- to its center too, or the magnet will wobble as the crate turns.
local function pull(crate, magnets)
  local x = crate.x + 8 * (crate.cosine - crate.sine)
  local y = crate.y + 8 * (crate.sine + crate.cosine)
  if x >= bay_x and y >= bay_y then
    world.destroy(crate.instance)
    net.topic.saved = net.topic.saved + 1
    return
  end

  -- In co-op the nearest magnet wins. Slot order breaks ties.
  local nearest, distance
  for _, m in ipairs(magnets) do
    local d = (m.x - x)^2 + (m.y - y)^2
    if not distance or d < distance then nearest, distance = m, d end
  end
  if not nearest then return end

  -- Cap the pull and damp it with measured velocity. The last term
  -- counteracts gravity for a solid 16 x 16 crate.
  local fx = mathx.clamp(6 * (nearest.x - x), -240, 240) - 18 * crate.vx
  local fy = mathx.clamp(6 * (nearest.y - y), -240, 240) - 18 * crate.vy - 24
  world.apply_force(crate.ref, fx, fy)
end

function game.on_world()
  game.rules_version = "salvage-1"
  world.map_generator({
    {kind="lua", x=0, y=320, width=640, height=384, generate=require("hold")},
  }, {{x=0, y=320, columns=10, rows=6}})
  local skin = asset.image(texture.rows {
    "########",
    "#Yhhhhb#",
    "#hYwwGb#",
    "#hwYGwb#",
    "#hwGYwb#",
    "#hGwwYb#",
    "#bbbbbb#",
    "########",
  })
  local crate = asset.prop {image=skin, width=16, height=16, spin=true}
  skin:release()

  local function reset()
    for _, x in ipairs(cargo) do world.spawn(crate, x, 506) end
    net.topic.saved = 0
  end

  function game.on_start()
    world.add_active_zone(0, 320, 640, 384)
  end

  function game.on_tick(tick)
    local magnets, restart = {}, tick == "1"
    for _, p in ipairs(world.players()) do
      local input = p.input
      if input and input.op == "custom" then restart = true end
      if input and input.up then magnets[#magnets + 1] = input end
    end
    -- A ref is valid only in this tick. An instance ID lasts until removal.
    for _, piece in ipairs(world.props()) do
      if restart then
        world.destroy(piece.instance)
      else
        pull(piece, magnets)
      end
    end
    if restart then reset() end
  end
end

local held, x, y
function window.on_event(e)
  if not e.editable or e.kind == "blur" or e.kind == "leave" then held = false end
  if e.kind == "key_down" and e.key == "Escape" then return true end
  if not e.editable then return end
  if e.kind == "key_down" and e.key == "R" and not e.repeated and e.pending == 0 then
    window.press {op="custom"}
  end
  if e.kind == "button_down" and e.button == 1 then held = e.in_view end
  if e.kind == "button_up" and e.button == 1 then held = false end
  x, y = e.world_x, e.world_y
end

function window.on_sample(s)
  if held then return {up=true, x=x, y=y} end
  if s.demo then
    local t = s.step % 360
    if t < 84 then return {up=true, x=140, y=408} end
    if t < 156 then return {up=true, x=320, y=408} end
    if t < 216 then return {up=true, x=320, y=542} end
    if t < 308 then return {up=true, x=550, y=542} end
  end
  return {}
end

function window.on_draw(f, ui)
  if f.connecting then return end
  local saved = net.topic.saved or 0
  local dy = f.top - f.world_top
  ui.rect(0, 0, f.width, f.top, 0x151e33)
  ui.text(12, 8, "SALVAGE   Hold left mouse to attract cargo   R Restart", 0xfde3a8)
  ui.text(f.width - 104, 8, "SAVED " .. saved .. "/" .. #cargo, 0x7ef5bd)
  ui.rect(bay_x - f.left, bay_y + dy, 104, 60, 0x7ef5bd, true)
  ui.grid(bay_x + 4 - f.left, bay_y + 4 + dy, 98, 56, 8, 0x7ef5bd)
  ui.text(bay_x + 20 - f.left, bay_y + 26 + dy, "RECOVERY", 0x151e33)
  for _, p in ipairs(f.players) do
    local m = p.input
    if m and m.up and m.x then
      local cx, cy = m.x - f.left, m.y + dy
      ui.ring(cx, cy, 20, p.color)
      ui.ring(cx, cy, 14, p.color)
      ui.line(cx - 5, cy, cx + 5, cy, 0xffffff)
      ui.line(cx, cy - 5, cx, cy + 5, 0xffffff)
    end
  end
  if saved == #cargo then
    local center = math.floor(f.width / 2)
    ui.rect(center - 108, f.top + 64, 216, 32, 0x151e33)
    ui.text(center - 88, f.top + 76, "ALL CLEAR   R New load", 0x7ef5bd)
  end
end

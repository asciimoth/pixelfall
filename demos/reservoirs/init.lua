world.define_materials {
  prop="wood",
  materials={
    {name="rock", type="solid", color=0x495573},
    {name="wood", type="solid", color=0xbb663e, float=true},
    {name="sand", type="powder", color=0xffbb4d},
    {name="water", type="liquid", color=0x118adc, alpha=175, quench=true},
  },
}

game.name = "Reservoirs"
window.camera.x, window.camera.y = 352, 512
window.margin_top = 24

-- Each tank occupies exactly two chunks. Leave a dry chunk between neighbors.
local left, top, bottom = 128, 448, 572
local jobs = {1, 2, 3, 4}
local function tank_x(i)
  return left + (i - 1) * 128
end

function game.on_world()
  game.rules_version = "reservoirs-1"
  local layers = {}
  local function box(x, y, width, height, material)
    layers[#layers + 1] = {kind="fill", x=left+x, y=top+y, width=width, height=height,
                           material=material}
  end
  for x = 0, 384, 128 do
    box(x, 0, 4, 128)
    box(x + 60, 0, 4, 128)
    box(x + 4, 124, 56, 4)
    box(x + 4, 56, 56, 68, "water")
  end
  world.map_generator(layers)

  function game.on_start()
    -- No characters are needed to keep the pumps and water running.
    world.add_active_zone(left, top, 448, 128)
    net.topic.targets = {36, 98, 62, 84}
  end

  function net.on_message.level(slot, request)
    if type(request) ~= "table" then return end
    local i, depth = request.tank, request.depth
    if type(i) ~= "number" or not jobs[i] then return end
    if type(depth) ~= "number" or depth % 1 ~= 0 or depth < 12 or depth > 104 then return end
    local targets = net.topic.targets
    targets[i] = depth
    net.topic.targets = targets
  end

  function game.on_tick()
    -- Service one tank per tick. Count all the water, including falling drops
    -- in the grid, so waves at the surface don't switch the pump on and off.
    local i = timer.work_slice(jobs, 1)[1]
    local x = tank_x(i)
    local water = world.count_material("water", x, top, 64, 128)
    if not water then return end
    local depth = math.floor(water / 56 + 0.5)
    local target = net.topic.targets[i]
    -- A radius-six pulse moves up to 113 cells, about two rows.
    if depth < target - 1 then
      world.spawn_material("water", x + 32, top + 8, 6)
    elseif depth > target + 1 then
      world.spawn_material("air", x + 32, bottom - 7, 6)
    end
    net.topic["depth." .. i] = depth
  end
end

local function selection(f)
  if not f.in_view then return end
  local x, y = f.world_x, f.world_y
  if y < top or y >= bottom then return end
  for _, i in ipairs(jobs) do
    if x >= tank_x(i) and x < tank_x(i) + 64 then
      return i, mathx.clamp(bottom - y, 12, 104)
    end
  end
end

function window.on_event(e)
  if e.kind == "key_down" and e.key == "Escape" then return true end
  if e.editable and e.kind == "button_down" and e.button == 1 then
    local i, depth = selection(e)
    if i then net.send_host("level", {tank=i, depth=depth}) end
  end
end

local read_targets = net.topic_reader("targets")
function window.on_draw(f, ui)
  ui.rect(0, 0, f.width, f.top, 0x102436)
  ui.text(12, 8, "RESERVOIRS   Click inside a tank to set its water level", 0xb5f5ed)
  local targets = read_targets()
  if f.connecting or not targets then return end
  local hover, preview = selection(f)
  local floor_y = f.top + bottom - f.world_top
  for _, i in ipairs(jobs) do
    local x = tank_x(i) - f.left
    local depth = net.topic["depth." .. i] or 0
    local delta = targets[i] - depth
    local label = delta > 1 and "FILL" or delta < -1 and "DRAIN" or "HOLD"
    local color = math.abs(delta) <= 1 and 0x84eeca or 0xffc66d
    ui.rect(x - 8, floor_y - 158, 80, 24, 0x102436)
    ui.text(x, floor_y - 150, string.format("%02d %-5s", i, label), color)
    ui.rect(x - 8, floor_y + 12, 80, 24, 0x102436)
    ui.text(x, floor_y + 20, string.format("%3d/%3d", depth, targets[i]), 0xd4e8f1)
    for d = 12, 104, 8 do
      ui.line(x - 6, floor_y - d, x, floor_y - d, 0x92abbf)
    end
    ui.rect(x - 6, floor_y - targets[i], 76, 2, color)
    if i == hover then
      ui.line(x, floor_y - preview, x + 63, floor_y - preview, 0xffffff)
    end
  end
end

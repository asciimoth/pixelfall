world.define_materials {
  prop="wood",
  materials={
    {name="rock", type="solid", color=0x495573},
    {name="wood", type="solid", color=0xbb663e, float=true},
    {name="sand", type="powder", color=0xffbb4d},
    {name="water", type="liquid", color=0x118adc, alpha=175, quench=true},
  },
}

game.name = "HUD"
window.margin_top = 20
window.margin_bottom = 20
local widgets = require("widgets")

-- Give the minimap a shoreline to chart.
function game.on_world()
  local coast = {{kind="fill", y=520}}
  for x = 128, 512, 64 do
    coast[#coast + 1] = {kind="fill", material="water", x=x, y=520, width=64,
                          height=56 - math.abs(x - 320) / 4}
  end
  world.map_generator(coast)
end

-- These preferences belong to this window. Keep the table the controls refer to.
local cursor = {}
local colors = {0xffdd33, 0xff8065, 0xe699ff, 0x70bdff, 0x69ebcc}
local function reset()
  cursor.shape, cursor.radius, cursor.color = "Ring", 10, colors[1]
  cursor.tint, cursor.map = true, true
end
reset()

local panel = {x=8, y=28, w=184, h=232}
local collapsed = false
local function toggle_panel()
  widgets.cancel()
  collapsed = not collapsed
  panel.h = collapsed and 28 or 232
end

-- Register once, in keyboard focus order. Hidden controls receive no input.
local closed = {widgets.button(162, 32, 22, "+", "Show cursor controls", toggle_panel)}
local controls = {
  widgets.button(162, 32, 22, "-", "Hide cursor controls", toggle_panel),
  widgets.slider(76, 82, 106, 2, 16, cursor, "radius"),
}
for i, shape in ipairs({"Ring", "Box", "Cross"}) do
  controls[#controls+1] = widgets.button(18+(i-1)*56, 116, 52, shape, "Select " .. shape,
    function() cursor.shape = shape end,
    function() return cursor.shape == shape end)
end
for i, color in ipairs(colors) do
  controls[#controls+1] = widgets.swatch(18+(i-1)*34, 144, color, cursor, "color")
end
controls[#controls+1] = widgets.checkbox(18, 170, 164, "Tint cells", "Tint the disk under the cursor",
                                        cursor, "tint")
controls[#controls+1] = widgets.checkbox(18, 192, 164, "Minimap", "Show or hide the minimap",
                                        cursor, "map")
controls[#controls+1] = widgets.button(18, 222, 164, "Reset defaults", "Restore all settings", reset)

window.on_motion = widgets.motion

function window.on_event(e)
  if e.kind == "key_down" and not e.repeated then
    if e.key == "Escape" then return true end
    if e.key == "M" then cursor.map = not cursor.map end
    if e.key == "H" then toggle_panel() end
  end
  widgets.event(collapsed and closed or controls, e)
end

local chart = {}
-- Don't paint a world preview through the panel or during a slider drag.
function window.on_preview(f, fx)
  chart.x, chart.y = f.width-f.map_width-8, f.top+8
  chart.w, chart.h = f.map_width, f.map_height
  if widgets.captured() or widgets.contains(panel, f) then return end
  if cursor.map and widgets.contains(chart, f) then return end
  local x, y = math.floor(f.x), math.floor(f.y)
  if not f.in_view then return end
  f.aim_x, f.aim_y = x, y
  if cursor.tint then fx.tint(x, y, cursor.radius, cursor.color, false) end
end

local function reticle(ui, x, y)
  local r, color = cursor.radius + 1, cursor.color
  if cursor.shape == "Ring" then
    ui.ring(x, y, r, color)
  elseif cursor.shape == "Box" then
    ui.rect(x-r, y-r, 2*r+1, 2*r+1, color, true)
  else
    ui.line(x-r, y, x+r, y, color)
    ui.line(x, y-r, x, y+r, color)
  end
  if cursor.shape ~= "Cross" then
    ui.line(x-2, y, x+2, y, color)
    ui.line(x, y-2, x, y+2, color)
  end
  ui.point(x, y, 0xffffff)
end

local function draw_panel(f, ui)
  local x, y, w, h = panel.x, panel.y, panel.w, panel.h
  ui.rect(x+2, y+3, w, h, 0x080e1c)
  ui.rect(x, y, w, h, 0x16243a)
  ui.rect(x, y, w, 28, 0x243853)
  ui.text(x+10, y+10, "CURSOR", 0x69ebcc)
  if not collapsed then
    ui.rect(18, 60, 48, 48, 0x0b1324)
    ui.grid(22, 64, 48, 48, 8, 0x415674)
    reticle(ui, 42, 84)
    ui.text(76, 68, "Radius", 0xc4d2e8)
    ui.text(142, 68, string.format("%2d px", cursor.radius), cursor.color)
  end
  local hint = widgets.draw(collapsed and closed or controls, f, ui)
  if not collapsed then ui.text(154, 198, "[M]", 0x91a7c6) end
  return hint
end

function window.on_draw(f, ui)
  if f.connecting then return end
  ui.rect(0, 0, f.width, f.top, 0x10162c)
  ui.text(8, 6, "Tick " .. f.tick, 0xffffff)
  ui.text(f.width-72, 6, "H  Panel", 0x69ebcc)
  window.cursor_visible = not f.aim_x
  if f.aim_x then
    local x, y = f.aim_x, f.aim_y
    ui.text(142, 6, string.format("Cell %d, %d", f.world_x, f.world_y), cursor.color)
    ui.push_clip(0, f.top, f.width, f.height)
    reticle(ui, x, y)
    ui.pop_clip()
  end

  if cursor.map then ui.minimap(chart.x, chart.y) else ui.minimap() end
  local hint = draw_panel(f, ui)
  ui.rect(0, f.top+f.height, f.width, f.bottom, 0x10162c)
  ui.text(8, f.top+f.height+6, hint or "Tab  Focus    Enter  Select    Esc  Exit", 0xc4d2e8)
end

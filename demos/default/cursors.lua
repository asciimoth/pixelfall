local tools = require("tools")
local cut = require("cut")
local s = require("controls")
local floor = math.floor
local cursors = {}

local colors, names = {}, {}
for _, t in ipairs(tools) do
  if t.material then colors[t.material], names[t.material] = t.color, t.name end
end

local props = {barrel="BARREL", fir="FIR", bomb="BOMB", arrow="ARROW", grain="WOOD PROP",
               trolley="TROLLEY"}

local function inspect(f, fx, x, y)
  -- Use displayed body positions, including local movement prediction.
  local hit
  for _, p in ipairs(f.players) do
    if p.x and x >= p.x and x < p.x + 6 and y >= p.y and y < p.y + 10 then
      hit = p.slot
      if hit == f.slot then break end
    end
  end
  if hit then return "PLAYER " .. (hit + 1) end

  local material, layer, image, airborne = fx.cell(x, y)
  if not material then return end
  if layer and (layer == "foreground" or material == "air") then
    if image then
      local _, name = texture.info(image)
      if props[name] then return props[name] end
    end
    -- Paint and missing textures can hide a prop's original artwork.
    if layer == "background" then return "PROP" end
    return material:upper() .. " PROP"
  end
  if material == "air" then return end
  local name = names[material] or material:upper()
  if airborne then return name .. " DROP" end
  return name
end

local function project(f, x, y)
  return x - f.left, y - f.world_top + f.top
end

local function pending(f, fx, player, sample)
  local op, radius = sample.op, sample.radius
  local x, y = project(f, sample.x, sample.y)
  if op == "dig" then
    x, y = project(f, player.world_x + 3, player.world_y + 14)
    fx.tint(x, y, 6, 0x14213b, false)
  -- A pending world target may be far beyond the drawing coordinate range.
  elseif x < -16 or x >= f.width + 16 or y < f.top - 16 or y >= f.top + f.height + 16 then
    return
  elseif op == "paint" or op == "spray" then
    fx.paint(x, y, op == "paint" and radius or nil)
  elseif op == "fill" then
    fx.tint(x, y, radius, colors[sample.material], true)
  elseif op == "cool" then
    fx.tint(x, y, radius, 0x73ecff, false)
  elseif op == "mix" then
    fx.tint(x, y, radius, tools.mix.color, false)
  elseif op == "ignite" or op == "heat" then
    fx.tint(x, y, radius, 0xff8264, false)
  elseif op == "erase" or op == "cut" then
    fx.tint(x, y, op == "cut" and 16 or radius, 0x14213b, false)
  end
end

function cursors.preview(f, fx)
  local x, y = floor(f.x), floor(f.y)
  f.inside = s.inside(f)
  if f.inside and not (f.debug_right and x < f.debug_right and y < f.debug_bottom) then
    f.hover = inspect(f, fx, x, y)
  end
  local player = f.players[f.slot + 1]
  if not player or (s.lobby and s.lobby.watching) then return end
  for _, input in ipairs(f.pending) do pending(f, fx, player, input) end
  local t = s.current()
  if t.op == "grab" then
    -- Highlight available grips even while the pointer is outside the canvas.
    if not f.inside then x, y = 0, 0 end
    f.ready = fx.pickable(x, y, f.slot, player.color) and f.inside
  elseif f.inside and (t.op == "spray" or t.op == "paint") then
    fx.paint(x, y, t.op == "paint" and s.radius or nil)
  elseif f.inside and t.first then
    f.blocked, f.loading = fx.placement(x, y, s.prop(t), t.background and s.ctrl or false,
                                         0xff8264, 0x742f46)
  end
end

local function crosses_bottom(panel, top, y)
  return panel and top < panel.y + panel.h and y >= panel.y + panel.h
end

local function caption(f, ui, x, y, radius, hover, label, color)
  local width = label and #label * 8 or 0
  if hover then width = width + (label and 4 or 0) + #hover * 8 end
  local left, top = x + radius + 4, y - radius - 11
  local map = s.show_map and s.map
  -- Switch sides beside the map, or draw below the pointer just under a panel.
  if top < f.top + 2 or crosses_bottom(map, top, y) or crosses_bottom(s.panel, top, y) then
    top = y + radius + 4
  end
  top = math.min(top, f.top + f.height - 10)
  if left + width + 2 > f.width or (map and top < map.y + map.h and left + width + 2 > map.x) then
    left = x - radius - width - 4
  end
  left = math.max(2, math.min(left, f.width - width - 2))
  if hover then
    ui.rect(left - 2, top - 2, width + 4, 12, 0x10162c)
    ui.text(left + width - #hover * 8, top, hover, 0xeaf1ff)
  end
  if label then
    if not hover then ui.text(left + 1, top + 1, label, 0x111827) end
    ui.text(left, top, label, color)
  end
end

-- Captions are part of the rendered frame. Show them at rest so a label
-- doesn't trail the native pointer across the screen.
local pointer_x, pointer_y, caption_at
local function settled(f)
  if pointer_x ~= f.x or pointer_y ~= f.y then
    pointer_x, pointer_y, caption_at = f.x, f.y, f.time_ms + 50
  end
  return f.time_ms >= caption_at
end

-- Only the local pointer can move between draws. A rendered fallback
-- can show its caption immediately, including on prop placement.
local function draw_pointer(f, ui, x, y, radius, color, square, pointer)
  if pointer then
    local native = ui.cursor(radius, color, 0x111827, square)
    window.cursor_visible = native
    if native then return settled(f) end
  end
  if square then
    ui.rect(x-radius-1, y-radius-1, 2*radius+3, 2*radius+3, 0x111827, true)
    ui.rect(x-radius, y-radius, 2*radius+1, 2*radius+1, color, true)
  else
    ui.ring(x, y, radius + 1, 0x111827)
    ui.ring(x, y, radius, color)
  end
  return true
end

local function cursor(f, ui, player, x, y, op, radius, auto, pointer)
  if x < 0 or x >= f.width or y < f.top or y >= f.top + f.height then return end
  if op == "cut" then radius = 16
  elseif op == "spray" then radius = floor(f.spray_width / 2) + 2
  elseif op == "grab" or op == "drag" or op == "toss" then radius = 3 end
  local square = false
  if op == "custom" then
    local tool, r, box = cut.decode(radius)
    if tool then radius, square = r, box end
  end
  if not draw_pointer(f, ui, x, y, radius, player.color, square, pointer) then return end
  local label = auto and "AUTO" or "P" .. (player.slot + 1)
  caption(f, ui, x, y, radius, pointer and f.hover, label, player.color)
end

local function marker(f, ui, p)
  if not p.x then return end
  local clearance = p.burning and 12 or 6
  local side = p.y < f.top + clearance + 2 and 1 or -1
  local tip = p.y + (side == 1 and 15 or -clearance)
  for i = 0, 2 do ui.rect(p.x + 1 - i, tip + side*i - 1, 4 + i*2, 3, 0x10162c) end
  for i = 0, 2 do ui.rect(p.x + 2 - i, tip + side*i, 2 + i*2, 1, p.color) end
end

local function grip(ui, p, x, y, op)
  if not p.grip_x then return end
  if x and (op == "drag" or op == "grab") then
    ui.line(p.grip_x, p.grip_y, x, y, p.color)
  end
  ui.rect(p.grip_x - 1, p.grip_y - 1, 3, 3, p.color)
end

function cursors.draw(f, ui)
  ui.push_clip(0, f.top, f.width, f.height)
  local player = f.players[f.slot + 1]
  if s.lobby and s.lobby.watching then player = nil end
  if player then marker(f, ui, player) end
  for _, p in ipairs(f.players) do
    local input = p.input
    local auto = f.demo and not s.button and input and not input.tap and
                 (input.op == "fill" or input.op == "ignite")
    if p ~= player or auto then
      if input and input.x then
        local x, y = project(f, input.x, input.y)
        if p ~= player then grip(ui, p, x, y, input.op) end
        cursor(f, ui, p, x, y, input.op, input.radius, p == player)
      elseif p ~= player then
        grip(ui, p)
      end
    end
  end
  if not player or not f.inside then window.cursor_visible = true end
  if player then
    local x, y = floor(f.x), floor(f.y)
    local t = s.current()
    if t == tools.drag and not f.inside then
      -- Use the same clamped world anchor as the drag after leaving the window.
      x, y = project(f, s.x, s.y)
    end
    grip(ui, player, x, y, t.op)
    if f.inside then
      if t.first then
        local color = f.loading and 0x99abc9 or f.blocked and 0xff6356 or player.color
        ui.outline(x, y, s.prop(t), t.background and s.ctrl or false, color, 0x111827)
        if draw_pointer(f, ui, x, y, 0, color, false, true) and f.hover then
          caption(f, ui, x, y, s.radius, f.hover)
        end
      elseif t.screen_cut then
        ui.rect(0, f.top, f.width, f.height, player.color, true)
        cursor(f, ui, player, x, y, nil, 2, false, true)
      else
        local radius = t.cut and cut.encode(t, s.radius, s.shift) or s.radius
        cursor(f, ui, player, x, y, t.op, radius, false, true)
      end
    end
  elseif f.hover then
    caption(f, ui, floor(f.x), floor(f.y), 4, f.hover)
  end
  ui.pop_clip()
end

return cursors

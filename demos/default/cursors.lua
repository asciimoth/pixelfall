local tools = require("tools")
local s = require("controls")
local floor = math.floor
local cursors = {}

local colors = {}
for _, t in ipairs(tools) do
  if t.material then colors[t.material] = t.color end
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
  elseif op == "ignite" or op == "heat" then
    fx.tint(x, y, radius, 0xff8264, false)
  elseif op == "erase" or op == "cut" then
    fx.tint(x, y, op == "cut" and 16 or radius, 0x14213b, false)
  end
end

function cursors.preview(f, fx)
  local player = f.players[f.slot + 1]
  if not player then return end
  for _, input in ipairs(f.pending) do pending(f, fx, player, input) end
  local t = s.current()
  local x, y = floor(f.x), floor(f.y)
  f.inside = s.inside(f)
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

local function cursor(f, ui, player, x, y, op, radius, auto)
  if x < 0 or x >= f.width or y < f.top or y >= f.top + f.height then return end
  if op == "cut" then radius = 16
  elseif op == "spray" then radius = floor(f.spray_width / 2) + 2
  elseif op == "grab" or op == "drag" or op == "toss" then radius = 3 end
  ui.ring(x, y, radius + 1, 0x111827)
  ui.ring(x, y, radius, player.color)
  local label = auto and "AUTO" or "P" .. (player.slot + 1)
  local left, top = x + radius + 3, y - radius - 9
  if left + 8 * #label >= f.width then left = x - radius - 8 * #label - 2 end
  if top < f.top then top = y + radius + 2 end
  ui.text(left + 1, top + 1, label, 0x111827)
  ui.text(left, top, label, player.color)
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
  window.cursor_visible = not f.inside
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
      else
        cursor(f, ui, player, x, y, t.op, s.radius)
      end
    end
  end
  ui.pop_clip()
end

return cursors

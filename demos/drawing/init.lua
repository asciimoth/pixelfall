game.name = "Drawing"
window.render_world = false
window.margin_top = 30
window.margin_bottom = 24

-- Store shapes in canvas cells relative to the center, so resizing just crops.
local shapes, draft = require("example"), nil
local colors = {0x64f3ca, 0xffc36b, 0xff819d, 0x958aff}
local tool, ink = 1, 1
local function draw(ui, shape, cx, cy)
  local x, y = cx + shape.x, cy + shape.y
  local dx, dy, color = shape.dx, shape.dy, colors[shape.ink]
  if shape.tool == 1 then
    ui.line(x, y, x+dx, y+dy, color)
  elseif shape.tool == 2 then
    ui.rect(math.min(x, x+dx), math.min(y, y+dy), math.abs(dx)+1, math.abs(dy)+1, color, true)
  else
    ui.ring(x, y, math.floor(math.sqrt(dx*dx + dy*dy)), color)
  end
end

local function center(f)
  return math.floor(f.width/2), f.top + math.floor(f.height/2)
end

local function inside(f)
  return f.x >= 0 and f.x < f.width and f.y >= f.top and f.y < f.top + f.height
end

function window.on_event(e)
  if e.kind == "key_down" and not e.repeated then
    if e.key == "Escape" then return true end
    if e.key == "Tab" then ink = ink % #colors + 1 end
    if e.key == "Z" then table.remove(shapes) end
    if e.key == "C" then shapes, draft = {}, nil end
    local n = tonumber(e.symbol)
    if n and n >= 1 and n <= 3 then tool = n end
  elseif e.kind == "blur" or e.kind == "leave" then
    draft = nil
  elseif inside(e) and e.kind == "button_down" and e.button == 1 then
    local cx, cy = center(e)
    draft = {tool=tool, ink=ink, x=math.floor(e.x)-cx, y=math.floor(e.y)-cy, dx=0, dy=0}
  elseif draft and (e.kind == "motion" or e.kind == "button_up") then
    local cx, cy = center(e)
    draft.dx = math.floor(e.x) - cx - draft.x
    draft.dy = math.floor(e.y) - cy - draft.y
    if e.kind == "button_up" and e.button == 1 then
      if #shapes == 256 then table.remove(shapes, 1) end
      shapes[#shapes+1], draft = draft, nil
    end
  end
end

function window.on_draw(f, ui)
  local w, h = f.width, f.height
  local cx, cy = center(f)
  ui.rect(0, 0, w, f.top+h+f.bottom, 0x18243a)
  for i, label in ipairs({"1 LINE", "2 BOX", "3 RING"}) do
    local x = 8 + (i-1)*68
    if tool == i then ui.rect(x, 5, 62, 20, colors[ink]) end
    ui.text(x+7, 11, label, tool == i and 0x0c1526 or 0xc4d2e8)
  end
  ui.text(w-148, 11, "TAB Color", 0xc4d2e8)
  for i, color in ipairs(colors) do
    local x = w-70 + (i-1)*16
    ui.rect(x, 10, 10, 10, color)
    if i == ink then ui.rect(x-2, 8, 14, 14, 0xffffff, true) end
  end

  ui.push_clip(0, f.top, w, h)
  ui.rect(0, f.top, w, h, 0x0b1221)
  ui.grid(cx % 16, cy % 16, w, f.top+h, 16, 0x3b5472)
  for _, shape in ipairs(shapes) do draw(ui, shape, cx, cy) end
  if draft then draw(ui, draft, cx, cy) end
  window.cursor_visible = not inside(f)
  if inside(f) then
    local x, y = math.floor(f.x), math.floor(f.y)
    ui.line(x-5, y, x+5, y, colors[ink])
    ui.line(x, y-5, x, y+5, colors[ink])
  end
  ui.pop_clip()
  ui.text(10, f.top+h+8, "Drag to draw    Z Undo    C Clear    ESC Exit", 0xc4d2e8)
end

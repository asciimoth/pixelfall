local tools = require("tools")
local palette = {}

function palette.contains(b, x, y)
  return x >= b.x and x < b.x + b.w and y >= b.y and y < b.y + b.h
end

local function prepare(entry, index)
  local ink = entry.color
  entry.dark = 299 * math.floor(ink / 65536) + 587 * (math.floor(ink / 256) % 256)
               + 114 * (ink % 256) < 120000
  return index <= 9 and index .. " " .. entry.name or entry.name
end

function palette.layout(s, f)
  if s.width == f.width then return end
  local bar = f.top + f.height
  s.width, s.limit, s.pages = f.width, f.width - 118, 1
  s.prev = {x=s.limit+2, y=bar+3, w=20, h=12}
  s.next = {x=f.width-26, y=bar+3, w=20, h=12}
  local x = 0
  for i, t in ipairs(tools) do
    -- The same entry can have different shortcuts in the two positions.
    t.label = prepare(t, i)
    t.shift_label = t.alternate and prepare(t.alternate, i) or t.label
    local w = math.max(#t.label, #t.shift_label) * 8 + 10
    if t.new_page or x + w > s.limit then x, s.pages = 0, s.pages + 1 end
    t.page, t.bounds = s.pages, {x=x+1, y=bar+4, w=w-2, h=20}
    x = x + w
  end
  s.page = tools[s.index].page
end

function palette.turn(s, delta)
  s.page = math.max(1, math.min(s.pages, s.page + delta))
end

function palette.click(s, e, select_index)
  for i, t in ipairs(tools) do
    if t.page == s.page and palette.contains(t.bounds, e.x, e.y) then
      select_index(i)
      return
    end
  end
  if palette.contains(s.prev, e.x, e.y) then palette.turn(s, -1) end
  if palette.contains(s.next, e.x, e.y) then palette.turn(s, 1) end
end

local function hint(ui, x, y, key, label)
  ui.text(x, y, key, 0xeaf1ff)
  ui.text(x + 8 * #key + 4, y, label, 0x99abc9)
end

local function arrow(f, ui, b, label, enabled)
  local hover = enabled and palette.contains(b, f.x, f.y)
  ui.rect(b.x, b.y, b.w, b.h, hover and 0x4b6187 or enabled and 0x324363 or 0x1b253d)
  ui.text(b.x + 6, b.y + 2, label, enabled and 0xeaf1ff or 0x687897)
end

function palette.draw(s, f, ui, player)
  local bar, current = f.top + f.height, s.current()
  local last
  for i, t in ipairs(tools) do
    if t.page == s.page then
      local b, entry = t.bounds, tools.entry(t, s.shift)
      local hover = palette.contains(b, f.x, f.y)
      local active = (current == tools.drag and t.op == "grab") or
                     (i == s.index and current == entry)
      local ink, dark = entry.color, entry.dark
      ui.rect(b.x, b.y, b.w, b.h, active and ink or hover and 0x324363 or 0x1b253d)
      if dark and active then ui.rect(b.x, b.y, b.w, b.h, 0xeaf1ff, true) end
      local label = s.shift and t.shift_label or t.label
      ui.text(b.x + b.w / 2 - #label * 4, bar + 10, label,
              dark and 0xeaf1ff or active and 0x10162c or ink)
      last = b.x + b.w
    end
  end
  local op = current.op
  if (op == "paint" or op == "spray" or current.bottom) and tools[s.index].page == s.page then
    local key = op == "paint" and "DRAG" or "CLICK"
    local message = current.bottom and "TO PLACE BASE" or "ON SOLIDS/PROPS"
    if last + 16 + 8 * (#key + #message) <= s.limit then
      hint(ui, last + 12, bar + 10, key, message)
    elseif last + 6 + 10 * 8 <= s.limit then
      hint(ui, last + 6, bar + 4, key, current.bottom and "TO" or "ON")
      ui.text(last + 6, bar + 16, current.bottom and "SET BASE" or "SOLID/PROP", 0x99abc9)
    end
  end
  arrow(f, ui, s.prev, "<", s.page > 1)
  arrow(f, ui, s.next, ">", s.page < s.pages)
  local page = s.page .. "/" .. s.pages
  ui.text(s.prev.x + 55 - 4 * #page, bar + 5, page, 0xc2cae0)
  local x, y = s.prev.x, bar + 16
  if current.cut and s.shift then hint(ui, x, y, "WHEEL", "RESIZE")
  elseif current.cut then hint(ui, x, y, "SHIFT", "SQUARE")
  elseif op == "drag" or op == "grab" then hint(ui, x, y, "LMB/MMB", "DRAG")
  elseif op == "spray" then hint(ui, x, y, "LMB", "STAMP")
  elseif current.background and s.ctrl then hint(ui, x, y, "CTRL", "BACK")
  elseif current.count == 1 then hint(ui, x, y, "LMB", "PLACE")
  elseif current.first or op == "paint" or op == "mix" then hint(ui, x, y, "WHEEL", "RESIZE")
  else
    hint(ui, x, y, "WASD", player.flying and "FLY" or "MOVE")
    hint(ui, s.width - 44, y, "Q", "KICK")
  end
end

return palette

window.refresh_on_draw = true
local tools = require("tools")
local cut = require("cut")
local palette = require("palette")
local damage = require("damage")
local floor, min, max = math.floor, math.min, math.max
local keys, flying, cycle = {}, false, 0
local state = {index=1, page=1, radius=6, x=0, y=0, show_map=true}
local lobby = menu and require("lobby")
state.lobby = lobby

function state.selected()
  return tools.entry(tools[state.index], state.shift)
end

function state.current()
  return state.held or state.selected()
end

function state.prop(t)
  if t.first then return t.first + min(t.count, state.radius) - 1 end
end

function state.inside(f)
  local x, y = f.x, f.y
  local u, v = f.world_x - f.origin_x, f.world_y - f.origin_y
  local covered = state.show_map and state.map and palette.contains(state.map, x, y)
               or state.panel and palette.contains(state.panel, x, y)
  local inside = f.in_view
      and u >= 0 and u < f.grid_width and v >= 0 and v < f.grid_height and not covered
  return inside, f.origin_x + max(0, min(f.grid_width - 1, u)),
                 f.origin_y + max(0, min(f.grid_height - 1, v))
end

local function sample(t)
  local s = {x=state.x, y=state.y, radius=state.radius, hide_cursor=not state.inside_world}
  if t then
    if t.cut then
      s.op, s.radius = "custom", cut.encode(t, state.radius, state.shift)
    elseif t.first then
      s.op, s.prop = "place", state.prop(t)
      s.background = t.background and state.ctrl
    else
      s.op, s.material = t.op or "fill", t.material
    end
  end
  return s
end

local function finish()
  if state.moved then window.press(sample({op="paint_end"})) end
  state.moved = false
end

local function cancel()
  finish()
  state.button, state.held = nil, nil
end

local function select_index(index)
  if state.button == 1 and state.held ~= tools.drag then cancel() end
  state.index, state.page = index, tools[index].page
end

local actions = {W="jump", E="dig", F="toggle_flight", Q="kick", R="custom"}
local function key_down(e)
  local key = e.key
  local shortcut = tonumber(e.symbol)
  if shortcut and shortcut >= 1 and shortcut <= 9 and tools[shortcut] then
    select_index(shortcut)
  elseif key == "Tab" then
    select_index((state.index - 1 + (e.shift and -1 or 1)) % #tools + 1)
  elseif key == "C" then
    select_index(tools.first_cut)
  elseif key == "Space" and state.inside_world then
    window.press(sample({op="cut"}))
  elseif key == "G" and state.inside_world then
    window.press(sample({op=e.shift and "shoot_fire_arrow" or "shoot_arrow"}))
  elseif actions[key] and not (key == "W" and flying) then
    window.press(sample({op=actions[key]}))
    if key == "F" then flying = not flying end
  end
end

local function wheel(e)
  if e.x >= 0 and e.x < e.width and e.y >= e.top + e.height and
     e.y < e.top + e.height + e.bottom then
    palette.turn(state, e.dy < 0 and 1 or -1)
    return
  end
  if not state.inside_world then return end
  local t = state.button == 3 and tools.erase or state.selected()
  if t.op == "spray" or t.count == 1 or t.screen_cut then return end
  local limit = t.count or 16
  if e.dy < 0 then
    state.radius = max(1, min(state.radius, limit) - 1)
  elseif state.radius < limit then
    state.radius = state.radius + 1
  end
end

local function press(e)
  if not state.inside_world then
    if e.button == 1 then palette.click(state, e, select_index) end
    return
  end
  if e.button < 1 or e.button > 3 then return end
  finish()
  state.button = e.button
  local t = e.button == 3 and tools.erase or e.button == 2 and tools.grab or state.selected()
  if t.screen_cut then
    cut.press_screen(e)
    state.held = nil
    return
  end
  window.press(sample(t))
  if t.op == "grab" then
    state.held = tools.drag
  elseif t.first or t.cut or t.op == "spray" then
    state.held = nil
  else
    state.held = t
  end
end

function window.on_event(e)
  palette.layout(state, e)
  state.shift, state.ctrl = e.shift, e.ctrl
  local kind = e.kind
  local down = kind == "key_down" and not e.repeated
  if lobby and kind ~= "shutdown" then
    if down and (e.key == "Escape" or (e.key == "F2" and lobby.info.link ~= "offline")) then
      cancel()
      keys = {}
      if e.key == "Escape" and not lobby.open then
        menu.finish()
      else
        lobby.toggle()
      end
      return
    end
    if lobby.open then lobby.click(e); return end
  end
  if down and e.key == "F3" then
    window.frame_metrics = not window.frame_metrics
    state.panel = nil
  end
  if down and e.key == "F4" then window.debug_render = not window.debug_render end
  if down and e.key == "M" then state.show_map = not state.show_map end
  if kind == "key_up" then keys[e.key] = nil end
  local playable = e.editable and not damage.respawn_seconds(e.slot)
  if (kind == "blur" or not playable) and next(keys) then keys = {} end
  if not playable then state.button, state.held, state.moved = nil, nil, nil end
  if e.pending == 0 then flying = e.flying end

  local inside, x, y = state.inside(e)
  state.inside_world = inside and playable
  -- Keep the last anchor until captured motion or release arrives outside.
  local dragging = state.held == tools.drag
  local captured = kind == "motion" or kind == "button_up"
  if inside or (dragging and (captured or e.x ~= -1 or e.y ~= -1)) then
    if state.held and state.held.op == "paint" and (x ~= state.x or y ~= state.y) then
      state.moved = true
    end
    state.x, state.y = x, y
  elseif state.button and not dragging then
    cancel()
  end
  if kind == "shutdown" or (down and e.key == "Escape") then
    cancel()
    return true
  end
  if kind == "blur" then cancel() end
  if not playable then return end
  if down then
    keys[e.key] = true
    key_down(e)
  elseif kind == "wheel" and e.dy ~= 0 then
    wheel(e)
  elseif kind == "button_down" and state.held ~= tools.drag then
    press(e)
  elseif kind == "button_up" and state.button == e.button then
    if state.held == tools.drag then window.press(sample({op="toss"})) end
    cancel()
  end
end

function window.on_sample(e)
  if not e.window and not e.demo then return end
  if (lobby and lobby.open) or damage.respawn_seconds(e.slot) then return {hide_cursor=true} end
  local s = sample(state.held)
  if keys.A ~= keys.D then s.left, s.right = keys.A, keys.D end
  if keys.W ~= keys.S then s.up, s.down = keys.W, keys.S end
  if e.demo and not state.button then
    local t = tools[(floor(e.step / 80) + e.slot) % 6 + 1]
    s.op, s.material = t.op or "fill", t.material
    s.x, s.y = e.left + (e.step * 2 + e.slot * 107) % 640, 434 + e.slot * 48
    s.hide_cursor = false
    local current = floor(e.step / (3 * e.hz)) + 1
    if cycle ~= current and e.pending == 0 then
      window.press {op="cut", x=e.slot % 2 == 1 and 380 or 260, y=511, radius=8}
      cycle = current
    end
  end
  return s
end

return state

-- Local GUI state. Each control uses the same rectangle for drawing and input.
local widgets = {}
local pressed, focus
local text, accent, dark = 0xe3efff, 0x69ebcc, 0x10192b

function widgets.contains(box, pointer)
  return pointer.x >= box.x and pointer.x < box.x + box.w
     and pointer.y >= box.y and pointer.y < box.y + box.h
end

local function hit(controls, pointer)
  for _, control in ipairs(controls) do
    if widgets.contains(control, pointer) then return control end
  end
end

function widgets.cancel()
  pressed, focus = nil, nil
end

function widgets.captured()
  return pressed ~= nil
end

function widgets.motion(x)
  focus = nil
  -- Keep dragging even when the pointer moves beyond the track.
  if pressed and pressed.drag then pressed.drag(x) end
end

function widgets.event(controls, e)
  if e.kind == "blur" or e.kind == "leave" or e.kind == "resize" then
    widgets.cancel()
  elseif e.kind == "button_down" and e.button == 1 then
    focus = nil
    pressed = hit(controls, e)
    if pressed and pressed.drag then pressed.drag(e.x) end
  elseif e.kind == "motion" then
    widgets.motion(e.x)
  elseif e.kind == "button_up" and e.button == 1 then
    local control = pressed
    pressed = nil
    -- Buttons activate on release over the same button, never on a drag past it.
    if control and control.drag then control.drag(e.x) end
    if control and control.click and widgets.contains(control, e) then control.click() end
  elseif e.kind == "key_down" and not pressed then
    if e.key == "Tab" then
      local step = e.shift and -1 or 1
      local index = e.shift and 1 or 0
      for i, control in ipairs(controls) do
        if control == focus then index = i end
      end
      focus = controls[(index - 1 + step) % #controls + 1]
    elseif focus and focus.adjust and (e.key == "Left" or e.key == "Right") then
      focus.adjust(e.key == "Left" and -1 or 1)
    elseif focus and focus.click and not e.repeated and (e.key == "Space" or e.key == "Return") then
      focus.click()
    end
  end
end

function widgets.draw(controls, f, ui)
  local hover = hit(controls, f)
  for _, control in ipairs(controls) do
    local hot = hover == control or focus == control
    local down = pressed == control and (hot or control.drag)
    control.draw(ui, hot, down)
    if focus == control then
      ui.rect(control.x-2, control.y-2, control.w+4, control.h+4, text, true)
    end
  end
  local current = pressed or focus or hover
  return current and current.hint
end

-- A plain button takes an action. An optional predicate keeps a choice lit.
function widgets.button(x, y, w, label, hint, click, selected)
  local b = {x=x, y=y, w=w, h=20, hint=hint, click=click}
  function b.draw(ui, hot, down)
    local active = selected and selected()
    local fill = down and 0x459b97 or active and accent or hot and 0x40587b or 0x283b57
    ui.rect(x, y, w, b.h, fill)
    ui.text(x + math.floor((w-#label*8)/2), y + (down and 7 or 6), label, active and dark or text)
  end
  return b
end

function widgets.checkbox(x, y, w, label, hint, state, key)
  local b = {x=x, y=y, w=w, h=20, hint=hint}
  function b.click() state[key] = not state[key] end
  function b.draw(ui, hot, down)
    if hot then ui.rect(x, y, w, b.h, down and 0x40587b or 0x283b57) end
    ui.rect(x+3, y+4, 12, 12, accent, not state[key])
    if state[key] then
      ui.line(x+5, y+9, x+8, y+12, dark)
      ui.line(x+8, y+12, x+12, y+7, dark)
    end
    ui.text(x+23, y+6, label, text)
  end
  return b
end

function widgets.slider(x, y, w, low, high, state, key)
  local b = {x=x, y=y, w=w, h=20, hint="Drag or use Left / Right to change radius"}
  local function set(value)
    state[key] = math.max(low, math.min(high, math.floor(value + 0.5)))
  end
  function b.drag(px) set(low + (high-low) * (px-x-4) / (w-8)) end
  function b.adjust(delta) set(state[key] + delta) end
  function b.draw(ui, hot, down)
    local fill = math.floor((w-8) * (state[key]-low) / (high-low))
    ui.rect(x+4, y+8, w-8, 4, 0x415674)
    ui.rect(x+4, y+8, fill, 4, accent)
    ui.rect(x+fill, y+3, 8, 14, (hot or down) and 0xffffff or accent)
  end
  return b
end

function widgets.swatch(x, y, color, state, key)
  local b = {x=x, y=y, w=28, h=20, hint="Choose a cursor color"}
  function b.click() state[key] = color end
  function b.draw(ui, hot, down)
    if state[key] == color or hot then ui.rect(x, y, b.w, b.h, text, true) end
    ui.rect(x+3, y+3, 22, 14, color)
    if state[key] == color or down then ui.rect(x+11, y+7, 6, 6, dark) end
  end
  return b
end

return widgets

game.name = "Canvas rendering"
window.render_world = false

local patch = canvas.new(2, 1)
local image, id, saved
local weak = setmetatable({}, {__mode = "v"})
local frame = 0

function game.on_role(role)
  if role == "host" then
    image = asset.image("C", 1, 1)
    id = texture.add("patch", "P", 1, 1)
  end
end

function window.on_draw(f, ui)
  frame = frame + 1
  if frame == 1 then
    -- A clipped draw should never retain or upload an invisible canvas.
    local hidden, visible = canvas.new(1, 1), canvas.new(1, 1)
    weak[1], weak[2] = hidden, visible
    ui.push_clip(0, 0, 10, 10)
    ui.image(10, 0, hidden)
    ui.image(0, 0, visible)
    ui.pop_clip()
    saved = ui.image
  elseif frame == 2 then
    collectgarbage()
    assert(not weak[1] and weak[2])
  elseif frame == 3 then
    collectgarbage()
    assert(not weak[2])
  end

  patch:point(0, 0, 0xff0000)
  ui.push_clip(5, 0, 30, 20)
  ui.image(0, 0, patch, 40, 20)
  ui.pop_clip()
  -- Updating the same texture must preserve the first queued draw.
  patch:point(0, 0, 0x00ff00, 128)
  ui.image(40, 0, patch, 40, 20, 128)
  ui.image(80, 0, id, 20, 20)
  ui.image(100, 0, "patch", 20, 20)
  ui.image(120, 0, image, 20, 20)
  if frame == 1 then
    local temporary = asset.image("g", 1, 1)
    ui.image(140, 0, temporary)
    temporary:release()
    assert(not pcall(ui.image, 0, 0, temporary))
  end
  assert(not pcall(ui.image, 0, 0, "missing"))
  if frame >= 3 then ui.point(150, 0, 0xffffff) end
end

function window.on_event(e)
  if e.kind == "key_down" and e.key == "Escape" then
    assert(not pcall(saved, 0, 0, patch))
    return true
  end
end

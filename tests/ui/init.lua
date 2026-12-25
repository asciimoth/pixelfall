-- No palette or shortcuts from the demo. The window belongs to slot one.
game.name = "Cursor test"
window.frame_details = true
window.refresh_on_draw = true
local mode, x, y = "all", 140, 540
local team = {[0]="red", "red", "blue"}
local saved, confirmed, last_frame, last_ui, private_target
local long_line, selection

world.define_materials {
  materials={{name="slate", type="solid", color=0x495573}},
}

function game.on_world()
  local image = asset.image("C", 1, 1, "tile", true)
  local front = asset.prop{image=image, width=8, height=8, anchor="bottom"}
  local back = asset.prop{width=8, height=8, anchor="bottom", layer="background"}
  function game.on_start()
    world.spawn(front, 200, 540)
    world.spawn(back, 220, 540)
  end
end

local startup_window = window
assert(not pcall(function() window.cursor = "pointer" end))
function window.on_open()
  assert(window == startup_window)
  selection = text.layout("Sample")
  long_line = text.layout(string.rep("W", 8192), 20)
  assert(type(window.key_down.A) == "boolean")
  assert(type(window.key_down["Left Shift"]) == "boolean")
  assert(type(window.mouse_down[1]) == "boolean" and type(window.mouse_down[32]) == "boolean")
  assert(not pcall(function() return window.key_down["bad key"] end))
  assert(not pcall(function() return window.mouse_down[0] end))
  assert(not pcall(function() return window.mouse_down[33] end))
  assert(not pcall(function() window.key_down.A = true end))
  assert(not pcall(function() window.mouse_down[1] = false end))
  assert(not pcall(function() window.key_down = {} end))
  assert(not pcall(window.text_area, 10, 10, 40, 10, 41))
  assert(window.cursor == "default")
  window.cursor = "pointer"
  assert(not pcall(function() window.cursor = "bad cursor" end))
  assert(window.cursor == "pointer")
  window.cursor = "default"
  assert(window.cursor == "default")
  assert(type(window.capture_mouse) == "boolean")
  assert(not pcall(function() window.capture_mouse = 1 end))
  assert(not pcall(function() window.has_clipboard_text = false end))
  window.clipboard = "héllo"
  assert(window.has_clipboard_text and window.clipboard == "héllo")
  assert(not pcall(function() window.clipboard = "bad\0text" end))
  assert(not pcall(function() window.clipboard = "\255" end))
  assert(window.clipboard == "héllo")
  window.clipboard = ""
  assert(window.clipboard == "")
  window.text_input = true
  window.text_area(-65536, 10, 65576, 10, 65566)
  window.text_area(10, 10, 40, 10, 30)
  window.text_area()
  window.text_input = false
end

function game.on_view()
  assert(not pcall(function() return window.key_down.A end))
  assert(not pcall(function() return window.mouse_down[1] end))
  if window.key_down then
    assert(not pcall(function() return window.clipboard end))
  else
    assert(window.clipboard == nil)
  end
  assert(not pcall(function() window.cursor = "text" end))
  confirmed = world.input[net.lobby.slot]
end

-- A key requests the team view. Only the host's reply switches the UI.
function net.on_client_message(slot, topic, bytes)
  if topic == "quit" then
    assert(slot == 1 and bytes == "")
    game.log("info", "Received final key")
    return
  end
  assert(slot == 1 and topic == "select" and bytes == "team")
  net.send_client(slot, "selected", bytes)
end

function net.on_host_message(topic, bytes)
  assert(topic == "selected" and bytes == "team" and mode == "all")
  mode = bytes
end

function window.on_event(e)
  -- The first network update can arrive while the connecting screen is still up.
  if e.editable then
    assert(last_frame and e.left == last_frame.left and e.world_top == last_frame.world_top)
    assert(e.width == last_frame.width and e.height == last_frame.height)
  end
  if saved then assert(not pcall(saved, 0, 0, 0, 0)) end
  if e.kind == "key_down" and not e.repeated then
    if e.editable and e.slot > 0 and e.key == "Escape" then net.send_host("select", "team") end
    if e.key == "P" then mode = "personal" end
    if e.key == "H" then mode = "hidden" end
    if e.key == "Right" then mode, x = "manual", x + 20 end
    if e.key == "Z" then
      if e.editable then net.send_host("quit", "") end
      return true
    end
  elseif e.kind == "button_down" then
    mode = "follow"
  end
  if mode == "follow" then
    x, y = e.world_x, e.world_y
  end
end

function window.on_sample(s)
  if s.window then return {x=x, y=y, hide_cursor=mode=="hidden"} end
  return {x=100 + s.slot*40, y=540}
end

function game.on_tick(tick)
  net.topic.clock = {tick=tonumber(tick)}
  for _, p in ipairs(world.players()) do
    if not p.x and p.input then
      world.place_player(p.slot, 317, 571)
      world.input[p.slot] = {op="toggle_flight"}
    end
  end
end

function window.on_preview(f, fx)
  local clock = net.topic.clock
  if f.tick > 0 then
    assert(clock.tick == f.tick)
    clock.tick = -1
  end
  -- The joining camera reaches the props when the local player spawns.
  if f.players[f.slot + 1].x then
    local col, row = 200 - f.left, 540 - f.world_top + f.top
    local material, layer, image, airborne = fx.cell(col, row)
    assert(material == "slate" and layer == "foreground" and image and airborne == false)
    local id = texture.find("tile")
    assert(not id or image == id)
    material, layer, image = fx.cell(col + 20, row)
    assert(material == "air" and layer == "background" and not image)
    material, layer = fx.cell(col + 40, row)
    assert(material == "air" and not layer)
  end
  assert(fx.cell(-1, 0) == nil and fx.cell(f.width, 0) == nil)
  assert(fx.cell(0, -2^31) == nil and fx.cell(0, f.height) == nil)
  assert(not pcall(fx.cell, 1.5, 0))
  f.cell = fx.cell
  fx.tint(-300, -300, 255, 0, false)
  fx.paint(-300, -300, 255)
  fx.paint(2^31-1, -2^31, 1)
  fx.tint(-2^31, -2^31, 2^31-1, 0, false)
  assert(not pcall(fx.paint, 0, 0, 256))
  assert(not pcall(fx.tint, 0, 0, 2^31, 0, false))
  assert(fx.size(64) == nil)
  if last_ui then assert(not pcall(last_ui.size, 64)) end
  f.preview_size = fx.size
  f.preview = fx.paint
end

function window.on_draw(f, ui)
  assert(type(f.time_ms) == "number" and type(f.focused) == "boolean")
  if f.connecting then
    assert(f.world_x == nil and f.world_y == nil and f.in_view == nil)
    return
  end
  assert(f.world_x == f.left + math.floor(f.x))
  assert(f.world_y == f.world_top + math.floor(f.y) - f.top)
  assert(f.in_view == (f.x >= 0 and f.x < f.width and f.y >= f.top and f.y < f.top + f.height))
  assert(f.players and f.pending)
  if window.frame_metrics then
    assert(f.live and f.cached and f.unconfirmed and f.bytes_sec and f.rtt)
  else
    assert(not (f.live or f.cached or f.unconfirmed or f.bytes_sec or f.rtt))
  end
  window.frame_metrics = not window.frame_metrics
  -- Preview and draw share the frame, but each read gets a fresh value.
  if f.tick > 0 then assert(net.topic.clock.tick == f.tick) end
  assert(not pcall(function() net.topic.clock = nil end))
  assert(f.top == 0 and f.bottom == 0 and f.slot == 1)
  assert(not pcall(f.preview, 10, 10, 1))
  assert(not pcall(f.cell, 0, 0))
  assert(ui.size(64) == nil and not pcall(f.preview_size, 64))
  assert(f ~= last_frame and (not last_ui or last_ui == ui))
  last_frame, last_ui = f, ui
  assert(not pcall(ui.ring, 0, 0, -1, 0))
  ui.ring(0, 0, 32768, 0)
  assert(not pcall(ui.ring, 0, 0, 2^31, 0))
  assert(not pcall(ui.rect, 0, 0, 2^31, 1, 0))
  assert(not pcall(ui.point, -2^31-1, 0, 0))
  ui.minimap(2^31-1, -2^31)
  assert(not pcall(ui.text, 0, 0, "bad\0text", 0))
  assert(not pcall(ui.point, 0, 0, 0x1000000))
  local input = f.players[f.slot + 1].input
  if confirmed then
    assert(input and input.x == confirmed.x and input.hide_cursor == confirmed.hide_cursor)
  end
  for _, sample in ipairs(f.pending) do
    if sample.hide_cursor then
      assert(sample.x == 140 and sample.y == 540)
      private_target = true
    end
  end
  saved = ui.ring
  window.cursor_visible = false
  assert(not window.cursor_visible)
  assert(not pcall(function() window.cursor_visible = 1 end))
  -- The viewport also clips oversized labels without an explicit ui.push_clip.
  ui.label(0, 0, long_line, 0xffffff)
  ui.rect(0, 0, f.width, f.height, 0x000000)
  -- The whole minimap including its markers must stay clipped out.
  ui.push_clip(0, 0, 1, 1)
  ui.minimap(380, 10)
  ui.pop_clip()
  -- Display both ends of a line wider than the maximum texture in one frame.
  ui.push_clip(100, 10, 64, 32)
  ui.label(100, 10, long_line, 0xffffff)
  ui.pop_clip()
  ui.push_clip(200, 10, 64, 32)
  ui.label(264 - long_line:size(), 10, long_line, 0xffffff)
  ui.pop_clip()
  assert(not pcall(ui.highlight, 0, 0, selection, 4, 2, 0))
  assert(not pcall(ui.highlight, 0, 0, selection, 0, 7, 0))
  assert(not pcall(ui.highlight, 0, 0, selection, 0, 6, 0, 1))
  ui.push_clip(100, 48, 12, 36)
  ui.highlight(96, 48, selection, 0, 6, 0xff0000)
  local _, h = selection:size()
  ui.highlight(96, 80 - h, selection, 0, 6, 0x00ff00, true)
  ui.pop_clip()
  ui.ring(30, 30, 0, 0xff0000)
  ui.ring(30, 30, 5, 0x00ff00)
  ui.ring(150, 280, 72, 0x0000ff)
  -- Signal once the sender saw its own target and the host hid it on the stream.
  if private_target and input and input.hide_cursor then
    assert(input.x == nil and input.y == nil)
    ui.rect(10, 10, 2, 2, 0xff0000)
  end
  for _, p in ipairs(f.players) do
    local visible = mode == "all" or p.slot == f.slot or
                    (mode == "team" and team[p.slot] == team[f.slot])
    if mode ~= "hidden" and visible and p.input and p.input.x then
      -- Plot each target in the same fixed chart, independently of camera motion.
      ui.rect(p.input.x-2, p.input.y-442, 5, 5, 0x00ff00)
    end
  end
end

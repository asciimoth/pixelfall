-- No palette or shortcuts from the demo. The window belongs to slot one.
game.name = "Cursor test"
local mode, x, y = "all", 140, 540
local team = {[0]="red", "red", "blue"}
local saved, confirmed, last_frame, last_ui, private_target

function game.on_view()
  confirmed = game.player(game.lobby().slot).input
end

-- A key requests the team view. Only the host's reply switches the UI.
function game.on_client_message(slot, topic, bytes)
  if topic == "quit" then
    assert(slot == 1 and bytes == "")
    game.log("info", "Received final key")
    return
  end
  assert(slot == 1 and topic == "select" and bytes == "team")
  game.send_client(slot, "selected", bytes)
end

function game.on_host_message(topic, bytes)
  assert(topic == "selected" and bytes == "team" and mode == "all")
  mode = bytes
end

function game.on_event(e)
  -- The first network update can arrive while the connecting screen is still up.
  if e.editable then
    assert(last_frame and e.left == last_frame.left and e.world_top == last_frame.world_top)
    assert(e.width == last_frame.width and e.height == last_frame.height)
  end
  if saved then assert(not pcall(saved, 0, 0, 0, 0)) end
  if e.kind == "key_down" and not e.repeated then
    if e.editable and e.slot > 0 and e.key == "Escape" then game.send_host("select", "team") end
    if e.key == "P" then mode = "personal" end
    if e.key == "H" then mode = "hidden" end
    if e.key == "Right" then mode, x = "manual", x + 20 end
    if e.key == "Z" then
      if e.editable then game.send_host("quit", "") end
      return true
    end
  elseif e.kind == "button_down" then
    mode = "follow"
  end
  if mode == "follow" then
    x, y = math.floor(e.x) + e.left, math.floor(e.y) + e.world_top
  end
end

function game.on_sample(s)
  if s.window then return {x=x, y=y, hide_cursor=mode=="hidden"} end
  return {x=100 + s.slot*40, y=540}
end

function game.on_tick(tick)
  game.replica("clock", {tick=tonumber(tick)})
  for _, p in ipairs(game.players()) do
    if not p.x and p.input then
      game.place_player(p.slot, 317, 571)
      game.input(p.slot, {op="toggle_flight"})
    end
  end
end

function game.on_preview(f, fx)
  local clock = game.replica("clock")
  if f.tick > 0 then
    assert(clock.tick == f.tick)
    clock.tick = -1
  end
  assert(not pcall(fx.tint, 0, 0, 100, 0, false))
  assert(fx.size(64) == nil)
  if last_ui then assert(not pcall(last_ui.size, 64)) end
  f.preview_size = fx.size
  f.preview = fx.paint
end

function game.on_draw(f, ui)
  if f.connecting then return end
  -- Preview and draw share the frame, but each read gets a fresh value.
  if f.tick > 0 then assert(game.replica("clock").tick == f.tick) end
  assert(not pcall(game.replica, "clock", nil))
  assert(f.top == 0 and f.bottom == 0 and f.slot == 1)
  assert(not pcall(f.preview, 10, 10, 1))
  assert(ui.size(64) == nil and not pcall(f.preview_size, 64))
  assert(f ~= last_frame and (not last_ui or last_ui == ui))
  last_frame, last_ui = f, ui
  assert(not pcall(ui.ring, 0, 0, -1, 0))
  assert(not pcall(ui.ring, 0, 0, 32768, 0))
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
  ui.pointer(false)
  ui.rect(0, 0, f.width, f.height, 0x000000)
  -- The whole minimap including its markers must stay clipped out.
  ui.clip(0, 0, 1, 1)
  ui.minimap(380, 10)
  ui.clip()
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

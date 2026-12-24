local monitor = {}
local mint, gold, white, muted = 0x58edc6, 0xffbd60, 0xe5f2ff, 0x91a6c7
local history, frozen, displayed = {}, nil, "0"
local floor = math.floor

-- Each entry records a real callback. Pausing only holds the displayed copy.
local function record(direction, peer, topic, payload, color, tick)
  tick = tick or net.lobby.tick
  if topic == "hello" then payload = "ready=" .. tostring(payload.ready) end
  if topic == "welcome" then payload = "player=" .. payload.player end
  table.insert(history, 1, {tick=tick, direction=direction, peer=peer,
                           topic=topic, payload=payload, color=color})
  history[25] = nil
end

function monitor.sent(peer, topic, payload)
  record("TO", peer, topic, payload, mint)
end

function monitor.received(peer, topic, payload)
  record("FROM", peer, topic, payload, gold)
end

function window.on_event(e)
  if e.kind ~= "key_down" or e.repeated then return end
  if e.key == "Escape" then return true end
  if e.key == "P" and e.editable and e.slot == 0 then
    net.send_host("ping", displayed)
    record("TO", "HOST", "ping", displayed, mint, displayed)
  end
  if e.key == "Space" then
    if frozen then frozen = nil else frozen = {unpack(history)} end
  end
end

-- A packet travels along each lane for a short time after the callback.
local function lane(ui, width, y, item, age)
  local ink = item.color
  local start, finish = 102, width - 102
  if item.direction == "FROM" then start, finish = finish, start end
  ui.line(start, y, finish, y, 0x37506c)
  local sign = start < finish and 1 or -1
  for i = 0, 4 do
    ui.line(finish - sign*i, y-i, finish - sign*i, y+i, ink)
  end
  if age < 60 then
    local x = floor(start + (finish - start) * age / 60)
    ui.rect(x-4, y-3, 9, 7, ink)
    ui.line(x-2, y-1, x+2, y-1, 0x10182a)
  end
  ui.text(width - 88, y-4, item.peer, ink)
end

function window.on_draw(f, ui)
  local w, h = f.width, f.height
  ui.rect(0, 0, w, h, 0x0b1221)
  ui.text(16, 14, "MESSAGE MONITOR", white)
  if f.connecting then
    ui.text(16, 44, "Connecting to host...", muted)
    return
  end

  displayed = tostring(f.tick)
  local rows = frozen or history
  local role = f.slot > 0 and "CLIENT P" .. (f.slot + 1) or f.mode
  local status = frozen and "PAUSED" or "LIVE"
  ui.text(w - 16 - #status * 8, 14, status, frozen and gold or mint)
  ui.rect(12, 36, w-24, 60, 0x17253b)
  ui.text(22, 62, role, white)
  local drawn = {}
  for _, row in ipairs(rows) do
    if not drawn[row.direction] then
      local y = row.direction == "TO" and 54 or 78
      local age = frozen and 60 or math.max(0, f.tick - tonumber(row.tick))
      lane(ui, w, y, row, age)
      drawn[row.direction] = true
    end
  end

  local topic, payload = floor(w * 0.53), floor(w * 0.75)
  ui.text(18, 112, "TICK", muted)
  ui.text(94, 112, "ROUTE", muted)
  ui.text(topic, 112, "TOPIC", muted)
  ui.text(payload, 112, "PAYLOAD", muted)
  for i = 1, math.min(#rows, floor((h - 180) / 20)) do
    local row = rows[i]
    local y = 130 + (i-1) * 20
    if i % 2 == 1 then ui.rect(12, y, w-24, 20, 0x121e32) end
    ui.text(18, y+6, row.tick, muted)
    ui.text(94, y+6, row.direction .. " " .. row.peer, row.color)
    ui.text(topic, y+6, row.topic, white)
    ui.text(payload, y+6, row.payload == "" and "(empty)" or row.payload, white)
  end

  local hint = "Ping carries the host tick. Pong echoes it."
  if f.slot == 0 then
    hint = f.mode == "SOLO" and "P  Ping local host" or "P  Ping    Join with make run DEMO=messages"
  end
  ui.text(16, h-38, hint, white)
  ui.text(16, h-19, frozen and "SPACE  Resume log" or "SPACE  Pause log", mint)
  ui.text(w-80, h-19, "ESC Exit", muted)
end

return monitor

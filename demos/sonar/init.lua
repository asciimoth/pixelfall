game.name = "Sonar"
game.render_world = false

local columns, rows, budget = 15, 9, 4
local function distance(a, b)
  return math.abs(a.x - b.x) + math.abs(a.y - b.y)
end

function game.on_world(seed)
  game.rules_version = "sonar-1"
  local function start(round)
    local draw = game.seed_word(seed, round)
    -- Keep the answer in the checkpoint. Only the clue history goes to peers.
    game.state = game.binary_encode {
      x=game.random_int(draw, 0, columns), y=game.random_int(draw, 1, rows),
    }
    game.topic.board = {round=round, pings=game.array()}
  end

  function game.on_start()
    start(1)
  end

  local function inside(n, limit)
    return type(n) == "number" and n >= 0 and n < limit and n % 1 == 0
  end

  function game.on_message.ping(slot, request)
    local board = game.topic.board
    if type(request) ~= "table" or request.round ~= board.round then return end
    if board.answer then
      if request.next == true then start(board.round + 1) end
      return
    end
    if not inside(request.x, columns) or not inside(request.y, rows) then return end
    for _, ping in ipairs(board.pings) do
      if distance(ping, request) == 0 then return end
    end
    local target = game.binary_decode(game.state)
    local d = distance(target, request)
    local ping = {x=request.x, y=request.y, range=d, slot=slot}
    board.pings[#board.pings + 1] = ping
    if d == 0 or #board.pings == budget then board.answer = target end
    game.topic.board = board
  end
end

local function layout(f)
  local step = math.floor(math.min((f.width - 32) / columns, (f.height - 84) / rows))
  return math.floor((f.width - columns * step) / 2), math.floor((f.height - rows * step) / 2), step
end

function game.on_event(e)
  if e.kind == "key_down" and e.key == "Escape" then return true end
  if not e.editable or (e.kind ~= "key_down" and e.kind ~= "button_down") then return end
  local board = game.topic.board
  if not board then return end
  if board.answer then
    if e.kind == "key_down" and not e.repeated and e.key == "R" then
      game.send_host("ping", {round=board.round, next=true})
    end
  elseif e.kind == "button_down" and e.button == 1 then
    local left, top, step = layout(e)
    local x, y = math.floor((e.x - left) / step), math.floor((e.y - top) / step)
    if x >= 0 and x < columns and y >= 0 and y < rows then
      game.send_host("ping", {round=board.round, x=x, y=y})
    end
  end
end

-- A cell is possible only if it agrees with every published range.
local function possible(cell, pings)
  for _, ping in ipairs(pings) do
    if distance(cell, ping) ~= ping.range then return false end
  end
  return true
end

local next_ping = game.lobby.hz
function game.on_sample(s)
  if not s.demo or not s.editable or s.step < next_ping then return end
  local board = game.topic.board
  if not board then return end
  next_ping = s.step + s.hz
  if board.answer then
    game.send_host("ping", {round=board.round, next=true})
    return
  end
  -- Two top corners give x+y and (columns-1)-x+y. A third ping confirms.
  local left, right
  for _, ping in ipairs(board.pings) do
    if ping.y == 0 and ping.x == 0 then left = ping.range end
    if ping.y == 0 and ping.x == columns - 1 then right = ping.range end
  end
  local x, y = 0, 0
  if left and right then
    x = (left - right + columns - 1) / 2
    y = left - x
  elseif left then
    x = columns - 1
  end
  game.send_host("ping", {round=board.round, x=x, y=y})
end

local read_board = game.topic_reader("board")
local candidates = {}
local mint, amber, white = 0x68f5cc, 0xffbd66, 0xc4e5f5
function game.on_draw(f, ui)
  ui.rect(0, 0, f.width, f.height, 0x091628)
  if f.connecting then return end
  local board, changed = read_board()
  if not board then return end
  local left, top, step = layout(f)
  local half = math.floor(step / 2)
  local pings = board.pings
  ui.text(left, top - 26, "SONAR   ROUND " .. board.round, mint)
  local status = string.format("PINGS  %d / %d", #pings, budget)
  ui.text(left + columns * step - 8 * #status, top - 26, status, white)

  for y = 0, rows - 1 do
    for x = 0, columns - 1 do
      local px, py = left + x * step, top + y * step
      local i = y * columns + x + 1
      if changed then candidates[i] = possible({x=x, y=y}, pings) end
      local live = candidates[i]
      ui.rect(px + 1, py + 1, step - 2, step - 2, live and 0x135052 or 0x102339)
      ui.rect(px + half - 1, py + half - 1, 2, 2, live and mint or 0x355171)
      if not board.answer and f.x >= px and f.x < px + step and f.y >= py and f.y < py + step then
        ui.rect(px, py, step, step, amber, true)
      end
    end
  end
  for _, ping in ipairs(pings) do
    local x, y = left + ping.x * step, top + ping.y * step
    ui.rect(x + 1, y + 1, step - 2, step - 2, amber)
    local label = tostring(ping.range)
    ui.text(x + half - 4 * #label, y + half - 4, label, 0x091628)
  end
  local hint = "Click to ping. Count steps across and down."
  local last = pings[#pings]
  if board.answer then
    local cx = left + board.answer.x * step + half
    local cy = top + board.answer.y * step + half
    ui.ring(cx, cy, half - 1, white)
    local result = last.range == 0 and ("P" .. (last.slot + 1) .. " FOUND IT") or "OUT OF PINGS"
    hint = result .. "   R for another round"
  elseif last then
    hint = "Green cells match all ranges. Ping the beacon."
  end
  ui.text(math.floor((f.width - 8 * #hint) / 2), top + rows * step + 18, hint, white)
end

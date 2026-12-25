world.define_materials {
  prop="wood",
  materials={
    {name="rock", type="solid", color=0x495573},
    {name="wood", type="solid", color=0xbb663e, float=true},
  },
}

game.name = "Gallery"
game.seed = 7
window.camera.x, window.camera.y = 320, 512
window.margin_top = 24
window.frame_details = true

local target_x, lanes = 456, {408, 512, 616}
local lifetime = 3 * net.lobby.hz
local perches = {512, 480, 544, 448, 576}

function game.on_world(seed)
  game.rules_version = "gallery-1"
  local target, shelf = require("props")(lifetime)

  local function start_round(number, lane)
    local y = lanes[lane]
    game.state = world.spawn(target, target_x, y)
    net.topic.round = {number=number, lane=lane, start=net.lobby.tick}
  end

  function game.on_start()
    world.add_active_zone(64, 384, 448, 320)
    for _, y in ipairs(lanes) do world.spawn(shelf, target_x, y + 21) end
    for _, y in ipairs(perches) do
      -- Stand near the lip so downward shots clear the platform.
      world.spawn(shelf, 78, y + 8)
    end
    start_round(1, 2)
  end

  function game.on_player_join(slot)
    world.place_player(slot, 93, perches[slot + 1] - 5)
    net.topic["score." .. slot] = 0
  end

  function game.on_player_leave(slot)
    net.topic["score." .. slot] = nil
  end

  -- Only the target belongs to this group. Two arrows can land in the same
  -- tick, but only the first hit earns a point.
  local group = {group=1}
  world.damage_sources[group] = "arrow"
  world.damage_handlers[group] = function(hit)
    local round = net.topic.round
    if hit.instance ~= game.state or round.winner then return end
    local key = "score." .. hit.source_slot
    if not net.topic[key] then return end
    net.topic[key] = net.topic[key] + 1
    round.winner = hit.source_slot
    net.topic.round = round
  end

  -- A hit shortens the fuse. A timeout and a hit take the same path here.
  function world.on_prop(instance, event)
    if instance ~= game.state or event ~= "exploded" then return end
    local round = net.topic.round
    net.topic.result = {lane=round.lane, winner=round.winner, tick=net.lobby.tick}
    local offset = 1 + rng.random_int(seed, round.number, #lanes - 1)
    start_round(round.number + 1, 1 + (round.lane - 1 + offset) % #lanes)
  end
end

local read_round = net.topic_reader("round")
function window.on_event(e)
  if e.kind == "key_down" and e.key == "Escape" then return true end
  if not e.editable or e.kind ~= "button_down" or e.button ~= 1 or e.pending >= 32 then return end
  if e.in_view then window.press {op="shoot_arrow", x=e.world_x, y=e.world_y} end
end

function window.on_sample(s)
  if s.demo and s.pending == 0 and s.step % 45 == 0 then
    local round = read_round()
    if round then
      window.press {op="shoot_arrow", x=target_x, y=lanes[round.lane] - 20}
    end
  end
  return {}
end

function window.on_draw(f, ui)
  if f.connecting then return end
  local round = read_round()
  if not round then return end
  local x, dy = target_x - f.left, f.top - f.world_top
  local y = lanes[round.lane] + dy
  ui.rect(0, 0, f.width, f.top, 0x161b31)
  ui.text(12, 8, "GALLERY   Click to fire   Aim high", 0xffe1a2)
  ui.text(f.width - 120, 8, "ROUND " .. round.number, 0xf4f7ff)
  for _, p in ipairs(f.players) do
    local score = net.topic["score." .. p.slot]
    if score then
      local left = 8 - f.left
      local top = perches[p.slot + 1] - 9 + dy
      ui.rect(left, top, 56, 18, 0x161b31)
      ui.text(left + 4, top + 5, string.format("P%d %3d", p.slot + 1, score), p.color)
    end
  end
  local remaining = mathx.clamp(1 - (f.tick - tonumber(round.start)) / lifetime, 0, 1)
  ui.rect(x - 32, y - 36, 64, 6, 0x161b31)
  ui.rect(x - 31, y - 35, math.floor(62 * remaining), 4, 0xffbf59)

  local result = net.topic.result
  if result then
    local age = f.tick - tonumber(result.tick)
    if age >= 0 and age < 45 then
      local cy = lanes[result.lane] + dy
      local color = result.winner and f.players[result.winner + 1].color or 0xff987b
      ui.ring(x, cy, 18 + age, color)
      ui.rect(x - 28, cy - 10, 56, 20, 0x161b31)
      local label = result.winner and "P" .. (result.winner + 1) .. " +1" or "MISS"
      ui.text(x - 20, cy - 4, label, color)
    end
  end
  if f.slot >= 0 and f.in_view then
    ui.ring(math.floor(f.x), math.floor(f.y), 6, 0xffffff)
  end
end

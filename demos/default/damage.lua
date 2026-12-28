local damage = {}
local cut = require("cut")
local limit, hz = 100, 60

local function status(slot)
  local hit = net.topic["damage." .. slot]
  if hit then return hit.points, hit.ticks, hit.x, hit.y end
  return 0, 0
end

-- Local callbacks can share a decoded value. Host gameplay must see pending writes.
local readers = {}
for slot = 0, 4 do readers[slot] = net.topic_reader("damage." .. slot) end

function damage.shown(slot)
  local hit = readers[slot]()
  return hit and hit.points or 0
end

function damage.respawn_seconds(slot)
  if slot < 0 then return end
  local hit = readers[slot]()
  if hit and hit.points > limit then return math.ceil(hit.ticks / hz) end
end

local spectating = false
function window.on_characters(viewer, spawned)
  if viewer < 0 then return end
  local hit = readers[viewer]()
  if not hit or hit.points <= limit then
    if spectating then window.camera.follow = nil end
    spectating = false
    return
  end

  spectating = true
  for i, present in ipairs(spawned) do
    local slot = i - 1
    if present and slot ~= viewer and not damage.respawn_seconds(slot) then
      window.camera.follow = slot
      return
    end
  end
  window.camera.x, window.camera.y = hit.x, hit.y
end

local function update(slot, points, ticks, x, y)
  net.topic["damage." .. slot] = {points=points, ticks=ticks, x=x, y=y}
end

local function reset(slot)
  net.topic["damage." .. slot] = nil
end

function damage.tick(spawn)
  for _, p in ipairs(world.players()) do
    local points, ticks, x, y = status(p.slot)
    if points > limit then
      if p.x then world.remove_player(p.slot) end
      -- Consume controls queued before this player saw the countdown.
      world.input[p.slot] = {hide_cursor=true}
      if ticks > 1 then
        update(p.slot, points, ticks - 1, x, y)
      elseif spawn(p.slot, true) then
        reset(p.slot)
      elseif ticks == 1 then
        update(p.slot, points, 0, x, y)
      end
    elseif p.input then
      local custom = p.input.op == "custom"
      if not p.x or (custom and p.input.radius <= 16) then spawn(p.slot) end
      if custom and p.input.radius > 16 then cut.apply(p.input) end
    end
  end
end

function damage.setup(seed)
  cut.setup_screen(function(slot) return status(slot) <= limit end)
  world.damage_sources.props = {"impact", "kick", "arrow", "burn", "blast"}
  world.damage_handlers.props = "carve"

  local blood = rng.seed_word(rng.seed_word(seed, 3), 1)
  world.damage_sources.players = {"fall", "impact", "kick", "burn", "arrow"}
  function world.damage_handlers.players(e)
    -- A burning arrow already puts the player into the heat pass.
    if e.kind == "arrow" and e.burning then return end
    local points = status(e.slot)
    if points > limit then return end
    points = math.min(points + math.ceil(e.amount), limit + 1)
    if points > limit then
      update(e.slot, points, 3 * hz, e.x, e.y)
    else
      update(e.slot, points, 0)
    end
    if e.kind ~= "burn" then
      local sample = rng.random_int(rng.seed_word(blood, e.tick), e.slot, 24)
      local side = sample < 12 and -1 or 1
      local vx = side * (1 + sample % 3)
      local vy = -1 - math.floor(sample / 3) % 4
      world.particle("blood", e.x, e.y, vx, vy)
    end
  end

  game.on_player_leave = reset
end

return damage

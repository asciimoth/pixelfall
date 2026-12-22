local damage = {}
local limit, hz = 100, 60

-- The public replica holds damage and remaining respawn ticks in two bytes
-- per slot. Read the authoritative bytes for host decisions and hit handling.
local displayed = ""
local zero = string.rep("\0", 2 * 5)

function damage.sync()
  displayed = game.replica()
end

local function status(bytes, slot)
  local i = 2 * slot + 1
  local points, ticks = bytes:byte(i, i + 1)
  return points or 0, ticks or 0
end

function damage.shown(slot)
  local points = status(displayed, slot)
  return points
end

function damage.respawn_seconds(slot)
  if slot < 0 then return end
  local points, ticks = status(displayed, slot)
  if points > limit then return math.ceil(ticks / hz) end
end

local function update(bytes, slot, points, ticks)
  if bytes == "" then bytes = zero end
  local i = 2 * slot
  displayed = bytes:sub(1, i) .. string.char(points, ticks) .. bytes:sub(i + 3)
  game.replica(displayed)
end

function damage.tick(spawn)
  damage.sync()
  for _, p in ipairs(game.players()) do
    local bytes = game.replica()
    local points, ticks = status(bytes, p.slot)
    if points > limit then
      if p.x then game.remove_player(p.slot) end
      -- Consume controls queued before the death screen reached this player.
      game.input(p.slot, {hide_cursor=true})
      if ticks > 1 then
        update(bytes, p.slot, points, ticks - 1)
      elseif spawn(p.slot, true) then
        update(bytes, p.slot, 0, 0)
      elseif ticks == 1 then
        update(bytes, p.slot, points, 0)
      end
    elseif p.input and (not p.x or p.input.op == "custom") then
      spawn(p.slot)
    end
  end
end

function damage.setup(seed)
  game.damage_sources("props", "impact", "kick", "arrow", "burn", "blast")
  game.damage_handlers("props", "carve")

  local blood = game.seed_word(game.seed_word(seed, 3), 1)
  game.damage_sources("players", "fall", "impact", "kick", "burn", "arrow")
  game.damage_handlers("players", function(e)
    -- A burning arrow already puts the player into the heat pass.
    if e.kind == "arrow" and e.burning then return end
    local bytes = game.replica()
    local points = status(bytes, e.slot)
    if points > limit then return end
    points = math.min(points + math.ceil(e.amount), limit + 1)
    update(bytes, e.slot, points, points > limit and 3 * hz or 0)
    if e.kind ~= "burn" then
      local sample = game.random_int(game.seed_word(blood, e.tick), e.slot, 24)
      local side = sample < 12 and -1 or 1
      local vx = side * (1 + sample % 3)
      local vy = -1 - math.floor(sample / 3) % 4
      game.particle("blood", e.x, e.y, vx, vy)
    end
  end)

  function game.on_player_leave(slot)
    local bytes = game.replica()
    if status(bytes, slot) > 0 then update(bytes, slot, 0, 0) end
  end
end

return damage

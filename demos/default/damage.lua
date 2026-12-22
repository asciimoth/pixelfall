local damage = {}
local limit, hz = 100, 60

local function status(slot)
  local hit = game.replica("damage." .. slot)
  if hit then return hit.points, hit.ticks end
  return 0, 0
end

function damage.shown(slot)
  local points = status(slot)
  return points
end

function damage.respawn_seconds(slot)
  if slot < 0 then return end
  local points, ticks = status(slot)
  if points > limit then return math.ceil(ticks / hz) end
end

local function update(slot, points, ticks)
  game.replica("damage." .. slot, {points=points, ticks=ticks})
end

local function reset(slot)
  game.replica("damage." .. slot, nil)
end

function damage.tick(spawn)
  for _, p in ipairs(game.players()) do
    local points, ticks = status(p.slot)
    if points > limit then
      if p.x then game.remove_player(p.slot) end
      -- Consume controls queued before the death screen reached this player.
      game.input(p.slot, {hide_cursor=true})
      if ticks > 1 then
        update(p.slot, points, ticks - 1)
      elseif spawn(p.slot, true) then
        reset(p.slot)
      elseif ticks == 1 then
        update(p.slot, points, 0)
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
    local points = status(e.slot)
    if points > limit then return end
    points = math.min(points + math.ceil(e.amount), limit + 1)
    update(e.slot, points, points > limit and 3 * hz or 0)
    if e.kind ~= "burn" then
      local sample = game.random_int(game.seed_word(blood, e.tick), e.slot, 24)
      local side = sample < 12 and -1 or 1
      local vx = side * (1 + sample % 3)
      local vy = -1 - math.floor(sample / 3) % 4
      game.particle("blood", e.x, e.y, vx, vy)
    end
  end)

  game.on_player_leave = reset
end

return damage

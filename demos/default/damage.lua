local damage = {}

-- The public replica holds one little-endian counter per slot. Only the HUD
-- uses this copy. Read the authoritative bytes on every hit, including after
-- a checkpoint restore.
local displayed = ""
local zero = string.rep("\0", 2 * 5)

function damage.sync()
  displayed = game.replica()
end

local function total(bytes, slot)
  local i = 2 * slot + 1
  local low, high = bytes:byte(i, i + 1)
  return high and low + high * 256 or 0
end

function damage.shown(slot)
  return total(displayed, slot)
end

local function update(bytes, slot, value)
  if bytes == "" then bytes = zero end
  local i = 2 * slot
  local counter = string.char(value % 256, math.floor(value / 256))
  displayed = bytes:sub(1, i) .. counter .. bytes:sub(i + 3)
  game.replica(displayed)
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
    local points = total(bytes, e.slot)
    if points == 65535 then return end
    update(bytes, e.slot, math.min(points + e.amount, 65535))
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
    if total(bytes, slot) > 0 then update(bytes, slot, 0) end
  end
end

return damage

game.name = "Movement"

function game.on_start()
  if game.lobby().role ~= "host" then return end
  for x = 0, 640, 16 do
    game.spawn_material("rock", x, 620, 12)
  end
end

local keys = {}
function game.on_event(e)
  if e.kind == "blur" or not e.editable then keys = {} end
  if e.kind == "key_up" then keys[e.key] = nil end
  if e.kind ~= "key_down" or e.repeated then return end
  if e.key == "Escape" then return true end
  if not e.editable then return end

  keys[e.key] = true
  if e.key == "Space" then game.press {op = "jump"} end
  if e.key == "R" then game.press {op = "custom"} end
end

function game.on_tick()
  for _, p in ipairs(game.players()) do
    if p.input and (not p.x or p.input.op == "custom") then
      game.place_player(p.slot, 317, 571)
    end
  end
end

-- Send held directions every tick.
function game.on_sample()
  if keys.A == keys.D then return {} end
  return {left = keys.A, right = keys.D}
end

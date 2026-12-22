game.name = "Sand timer"

function game.on_start()
  if game.lobby().role ~= "host" then return end

  -- Catch the falling sand on a ledge. There are 60 ticks per second.
  for x = 208, 352, 16 do
    game.spawn_material("rock", x, 610, 12)
  end
  local stream = game.every(6, function()
    game.spawn_material("sand", 262, 465, 4)
  end)
  game.after(300, function()
    game.cancel(stream)
  end)
end

function game.on_player_join(slot)
  if game.lobby().role == "host" then game.place_player(slot, 317, 571) end
end

-- Keep the simulation active around the player.
function game.on_sample()
  return {}
end

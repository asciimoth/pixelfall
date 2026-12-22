game.name = "Water"

function game.on_start()
  if game.lobby().role == "host" then
    for x = 240, 400, 16 do
      game.spawn_material("rock", x, 610, 12)
    end
  end
end

function game.on_player_join(slot)
  if game.lobby().role == "host" then game.place_player(slot, 317, 571) end
end

function game.on_sample()
  return {}
end

-- Convert a left click from the displayed view to a single world edit.
function game.on_event(e)
  if e.kind == "key_down" and e.key == "Escape" then return true end
  if e.editable and e.kind == "button_down" and e.button == 1 then
    game.press {
      op = "fill", material = "water", radius = 12,
      x = e.left + math.floor(e.x),
      y = e.world_top + math.floor(e.y) - e.top,
    }
  end
end

world.define_materials {
  prop="wood",
  materials={
    {name="rock", type="solid", color=0x495573},
    {name="wood", type="solid", color=0xbb663e, float=true},
    {name="sand", type="powder", color=0xffbb4d},
  },
}

game.name = "Sand timer"

function game.on_start()
  if net.lobby.role ~= "host" then return end

  -- Catch the falling sand on a ledge. There are 60 ticks per second.
  for x = 208, 352, 16 do
    world.spawn_material("rock", x, 610, 12)
  end
  local stream = timer.every(6, function()
    world.spawn_material("sand", 262, 465, 4)
  end)
  timer.after(300, function()
    timer.cancel(stream)
  end)
end

function game.on_player_join(slot)
  if net.lobby.role == "host" then world.place_player(slot, 317, 571) end
end

-- Keep the simulation active around the player.
function window.on_sample()
  return {}
end

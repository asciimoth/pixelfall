game.name = "Relocated castle"
function game.on_world(saved_seed)
  game.map_generator("map", {
    config = { castle_seed = saved_seed },
    groups = {{ x = 0, y = 0, columns = 10, rows = 5 }},
  })
end

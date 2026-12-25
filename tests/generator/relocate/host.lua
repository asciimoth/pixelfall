dofile("../../tests/materials.lua")
game.name = "Relocated castle"
function game.on_world(saved_seed)
  world.map_generator({{kind="lua", generate=require("map")(saved_seed)}},
                     {{x=0, y=0, columns=10, rows=5}})
end

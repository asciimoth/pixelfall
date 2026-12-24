game.name = "Generator"
local moss = game.image("wJgg", 4, 1)
local mask = game.image(("G"):rep(8), 4, 2)
local tree = game.prop {image=moss, mask=mask}
local shared = require("shared")
local generate = require("map.generate")(moss, tree)
game.map_generator {{kind="lua", generate=generate}}
shared.host = true
mask:release()

function game.on_window()
  assert(shared.generated)
end

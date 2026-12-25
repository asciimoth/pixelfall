dofile("../../materials.lua")
game.name = "Generator"
local moss = asset.image("wJgg", 4, 1)
local mask = asset.image(("G"):rep(8), 4, 2)
local tree = asset.prop {image=moss, mask=mask}
local shared = require("shared")
local generate = require("map.generate")(moss, tree)
world.map_generator {{kind="lua", generate=generate}}
shared.host = true
mask:release()

function window.on_open()
  assert(shared.generated)
end

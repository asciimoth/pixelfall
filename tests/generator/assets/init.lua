game.name = "Generator"
private = true
local moss = game.image('wJgg', 4, 1)
local mask = game.image('GGGGGGGG',4,2)
local tree = game.prop{image = moss, mask = mask}
local function invalid(name, options)
  assert(not pcall(game.map_generator, name, options))
end
invalid("")
invalid("../map")
invalid("map//nested")
invalid("map.")
invalid(".map")
invalid("map..generate")
invalid("map\0generate")
invalid("map", {unknown = 42})
assert(not pcall(game.map_generator, "map", {}, {}))
invalid("map", {assets = {[""] = moss}})
invalid("map", {assets = {["moss\0"] = moss}})
invalid("map", {assets = {tree = 42}})
invalid("map", {config = 1})
local cycle = {}
cycle.self = cycle
local leaf = {{}}
local chain = leaf
for i = 1, 1024 do chain = {chain} end
for _, value in ipairs({tree, moss, function() end, 0/0, math.huge, cycle,
                        setmetatable({}, {}), {[{}] = true}}) do
  invalid("map", {config = {nested = {value}}})
end

local shared = require("shared")
shared.host = true
local factory = require("map.generate")
assert(type(factory) == "function")
local list = {-3.5, false}
local config = {
  depth = chain, child = leaf,
  seed = shared.seed,
  a = list, b = list,
  [true] = {["a\0b"] = "x\0y"},
  [-0.5] = "",
}
local assets = {tree = tree, moss = moss}
for i = 1, 256 do assets[("alias"):rep(20) .. i] = moss end
assets.invalid = 42
invalid("map", {assets = assets, config = config})
assets.invalid = nil
game.map_generator("map.generate", {assets = assets, config = config})
config.seed = "changed"
list[1] = 99
moss:release() mask:release() tree:release()
invalid("again")

function game.on_window()
  assert(shared.host and config.seed == "changed" and list[1] == 99)
end

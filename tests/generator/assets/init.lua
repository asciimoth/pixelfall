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
invalid("map", {assets = {tree = 42}})
invalid("map", {config = 1})
local cycle = {}
cycle.self = cycle
local deep = {}
for i = 1, 64 do deep = {deep} end
-- A second, longer path to an already copied table still counts every level.
local leaf = {{}}
local chain = leaf
for i = 1, 61 do chain = {chain} end
invalid("map", {config = {a = leaf, b = {chain}}})
for _, value in ipairs({tree, moss, function() end, 0/0, math.huge, cycle, deep,
                        setmetatable({}, {}), {[{}] = true}}) do
  invalid("map", {config = {nested = {value}}})
end

local shared = require("shared")
shared.host = true
local factory = require("map.generate")
assert(type(factory) == "function")
local list = {-3.5, false}
local config = {
  depth = chain,
  seed = shared.seed,
  a = list, b = list,
  [true] = {["a\0b"] = "x\0y"},
  [-0.5] = "",
}
game.map_generator("map.generate", {assets = {tree = tree, moss = moss}, config = config})
config.seed = "changed"
list[1] = 99
moss:release() mask:release() tree:release()
invalid("again")

function game.on_window()
  assert(shared.host and config.seed == "changed" and list[1] == 99)
end

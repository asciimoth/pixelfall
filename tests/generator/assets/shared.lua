-- This module runs independently in the host and the map worker.
local buffer = require("string.buffer")
local rows = table.new(2, 1)
assert(next(rows) == nil)
rows[1], rows[2], rows.width = "w\0", "Jg", 2
local pixels = buffer.new()
pixels:put(rows[1], rows[2])
table.clear(rows)
assert(next(rows) == nil)
local row = lpeg.C(lpeg.P(2))
local first, second = (row * row * -lpeg.P(1)):match(pixels:get())
assert(first == "w\0" and second == "Jg" and #pixels == 0)
assert(pixels:put("old"):reset():put("new"):get() == "new")
assert(require("utf8") == utf8 and require("lpeg") == lpeg)
assert(require("table.new") == table.new and require("table.clear") == table.clear)
assert(require("string.buffer") == buffer)
assert(game.template("tile_{x}_{y}", {x = -64, y = 0}) == "tile_-64_0")

return { seed = game.seed_word("18446744073709551615", 3) }

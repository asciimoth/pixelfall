dofile("../materials.lua")
game.name = "Helper tests"

local function rejects(fn, ...)
    assert(not pcall(fn, ...))
end

-- Each global validates its own fields, including repeated assignments.
local functions = {
    game = "log", window = "press", world = "cell", net = "send_host",
    timer = "after", asset = "prop", texture = "add", canvas = "new",
    text = "layout", data = "array", rng = "random", mathx = "clamp",
}
for name, key in pairs(functions) do
    local api = _G[name]
    local fn = api[key]
    assert(type(fn) == "function")
    assert(getmetatable(api) == name)
    rejects(setmetatable, api, {})
    rejects(function() api[key] = nil end)
    rejects(function() api.unknown = true end)
    rejects(function() api[1] = false end)
    assert(api[key] == fn)
    if name ~= "game" then assert(game[key] == nil) end
end
assert(game.title == nil and game.texture_add == nil and game.on_draw == nil)
rejects(function() game.title = "Wrong namespace" end)
rejects(function() net.on_prop = function() end end)
rejects(function() world.on_client_message = function() end end)
rejects(function() window.on_tick = function() end end)
assert(world.layout == nil and type(text.layout) == "function")
rejects(function() window.cursor = "pointer" end)
assert(window.cursor == nil)

-- The linked libraries are ready at startup with native module lookup disabled.
assert(package.cpath == "" and require("utf8") == utf8)
local accent = "e" .. utf8.char(0x301)
local sample = "猫" .. accent .. "!"
assert(utf8.len(sample) == 4 and utf8.sub(sample, 2, -2) == accent)
assert(utf8.offset(sample, 2) == 4 and utf8.codepoint(sample, 4) == 0x65)
assert(utf8.upper("café") == "CAFÉ")
assert(utf8.normalize_nfc(sample) == "猫é!")
assert(utf8.isvalid("\0") and not text.valid_utf8("\0"))
assert(not utf8.isvalid("a\255") and utf8.invalidoffset("a\255") == 2)
local clusters = {}
for first, last in utf8.grapheme_indices(sample) do
    clusters[#clusters + 1] = sample:sub(first, last)
end
assert(#clusters == 3 and clusters[2] == accent)

local name = lpeg.C(lpeg.R("az")^1)
local amount = lpeg.R("09")^1 / tonumber
local give = lpeg.P("/give ") * name * " " * amount * -lpeg.P(1)
local material, count = give:match("/give sand 12")
assert(material == "sand" and count == 12)
assert(give:match("/give sand 12x") == nil)
rejects(lpeg.R, "abc")
rejects(table.new, {}, 0)
rejects(table.clear, false)
rejects(require("string.buffer").new, false)

local template = text.template
assert(template("", {}) == "")
assert(template("{{name}} {{{name}}}", {name = "猫"}) == "{name} {猫}")
assert(template("{_n2}{ok}/{_n2}/{ready}", {_n2 = -1.5, ok = false, ready = true}) ==
       "-1.5false/-1.5/true")
assert(template("é\0{text}!", {text = "{name}\0%1"}) == "é\0{name}\0%1!")
assert(template("{empty}", {empty = ""}) == "")
rejects(template, 5, {})
rejects(template, "{name}", "name")
for _, invalid in ipairs({"{", "}", "{name"}) do
    rejects(template, invalid, {name = "Zoë"})
end
for _, key in ipairs({"", "1", "a b", "a\0", "f()", "é"}) do
    rejects(template, "{" .. key .. "}", {[key] = "invalid"})
end
local ok, err = pcall(template, "{Name}", {name = "Zoë"})
assert(not ok and err:find("Name", 1, true))
local inherited = setmetatable({}, {__index = {name = "fallback"}})
rejects(template, "{name}", inherited)
local object = setmetatable({}, {__tostring = function() return "fallback" end})
for _, value in ipairs({object, print, math.huge, 0/0}) do
    rejects(template, "{x}", {x = value})
end
local half = string.rep("x", 512 * 1024)
assert(template(half .. half, {}) == half .. half)
assert(template(half .. half .. "{x}", {x = "!"}) == half .. half .. "!")
assert(template("{x}{x}", {x = half}) == half .. half)
assert(template("{x}{x}!", {x = half}) == half .. half .. "!")

rejects(function() rng.random = nil end)
assert(mathx.clamp(-5, -1, 3) == -1 and mathx.clamp(7, 1, 2) == 2)
assert(mathx.clamp(1.25, 0, 3) == 1.25)
assert(mathx.lerp(8, 0, 0.25) == 6 and mathx.lerp(0, 8, 1) == 8)
assert(mathx.lerp(-1e308, 1e308, 0.5) == 0)
assert(mathx.trunc(-2.7) == -2 and mathx.trunc(2.7) == 2 and mathx.trunc(-0.5) == 0)
assert(mathx.trunc(1e308) == 1e308)
rejects(mathx.trunc, math.huge)
rejects(mathx.trunc, "2")
rejects(mathx.clamp, 0, 1, 0)
rejects(mathx.clamp, 0/0, 0, 1)
rejects(mathx.lerp, 0, math.huge, 0)
rejects(mathx.lerp, 0, 1, 1.1)
rejects(mathx.lerp, 0, 1, -0.1)

local max = "18446744073709551615"
local min_coord, max_coord = -2^31, 2^31 - 1
game.seed = rng.seed_word(0, 0)
assert(game.seed == "16294208416658607535")
assert(rng.seed_word(max, max) == "13029008266876403067")
assert(rng.seed_xy(123, -1, min_coord) == rng.seed_word(123, "9223372041149743103"))
assert(rng.random(0, 0) * 2^53 == 7956156453446585)
assert(rng.random_int(0, 0, 3) == 1 and rng.random_int(0, 0, 1) == 0)
assert(rng.random_int(max, max, max_coord) == 1550608759)
rejects(rng.random_int, 0, 0, 0)
rejects(rng.random_int, 0, 0, 1.5)
assert(rng.random_int(0, 0, 2^53-1) == 184964832154816)
rejects(rng.random_int, 0, 0, 2^53)
rejects(rng.random_int, 0, 0, "2")
assert(rng.random_bytes(0, 0, 0) == "")
assert(rng.random_bytes(0, max, 2) == string.char(0, 0xe2))
local draws = rng.random_bytes(game.seed, 3, 32)
for i = #draws, 1, -1 do
    assert(draws:byte(i) == math.floor(rng.random(game.seed, i + 2) * 256))
end
rejects(rng.random, "1\0", 0)
rejects(rng.random, 2^53, 0)
rejects(rng.random, 0, max .. "0")
rejects(rng.random, 0, -1)
rejects(rng.seed_word, 0)
rejects(rng.seed_xy, 0, min_coord - 1, 0)
rejects(rng.seed_xy, 0, 0, 1.5)
assert(rng.random_bytes(max, 0, 65537):sub(-1) == rng.random_bytes(max, 65536, 1))
rejects(rng.random_bytes, max, 0, 2^31)

-- The full first draw modulo three is one, even though a Lua number
-- cannot represent the original 64-bit value exactly.
assert(rng.random_grid(0, 0, 0, 1, 1, "abc") == "b")
local choices = "\0PPJ"
local patch = rng.random_grid(max, -3, -1, 6, 4, choices)
assert(texture.crop(patch, 6, 4, 3, 0, 3, 4) ==
       rng.random_grid(max, 0, -1, 3, 4, choices))
assert(rng.random_grid(max, min_coord, max_coord, 3, 1, "\0") == "\0\0\0")
rejects(rng.random_grid, 0, 0, 0, 1, 1, "")
assert(rng.random_grid(0, 0, 0, 1, 1, 3):byte() == 1)
assert(rng.random_grid(0, 0, 0, 1, 1, 85, 32):byte() == 22)
assert(rng.random_grid(0, 0, 0, 1, 1, 256):byte() == 0xaf)
assert(rng.random_grid(0, 0, 0, 1, 1, 256, 1):byte() == 1)
assert(rng.random_grid(max, min_coord, max_coord, 1, 1, choices, nil, 2^53-1, 2^32) ==
       rng.random_grid(max, -1, 0, 1, 1, choices))
local blocks = rng.random_grid(max, -3, -4, 7, 8, choices, 32, 2, 3)
for y = 0, 7 do
    for x = 0, 6 do
        local bx, by = math.floor((x - 3) / 2), math.floor((y - 4) / 3)
        local sample = rng.random_grid(max, bx, by, 1, 1, choices, 32)
        assert(blocks:byte(y * 7 + x + 1) == sample:byte())
    end
end
assert(rng.random_grid(max, min_coord, max_coord, 1, 1, choices, nil, 65535, 65535) ==
       rng.random_grid(max, math.floor(min_coord / 65535), math.floor(max_coord / 65535),
                        1, 1, choices))
rejects(rng.random_grid, 0, 0, 0, 1, 1, 0)
rejects(rng.random_grid, 0, 0, 0, 1, 1, 257)
rejects(rng.random_grid, 0, 0, 0, 1, 1, 3, 0)
rejects(rng.random_grid, 0, 0, 0, 1, 1, 3, 65)
rejects(rng.random_grid, 0, 0, 0, 1, 1, 3, nil, 0)
assert(#rng.random_grid(0, 0, 0, 1, 1, 3, nil, 65536) == 1)
rejects(rng.random_grid, 0, 0, 0, 1, 1, 3, nil, nil, 1.5)
rejects(rng.random_grid, max, max_coord, 0, 2, 1, choices)
rejects(rng.random_grid, max, 0, max_coord, 1, 2, choices)
assert(#rng.random_grid(max, 0, 0, 256, 257, choices) == 256 * 257)
rejects(rng.random_grid, max, 0, 0, 65536, 65536, choices)

assert(rng.noise2d(0, 0, 0) == rng.random(0, 0))
local left = rng.random(0, 4294967295)
local right = rng.random(0, 0)
assert(math.abs(rng.noise2d(0, -0.75, 0) - mathx.lerp(left, right, 0.15625)) < 1e-15)
assert(rng.noise_grid(max, min_coord, max_coord, 1, 1, 2^32):byte() ==
       math.floor(rng.noise2d(max, -0.5, max_coord / 2^32) * 256))
local grid = rng.noise_grid(max, -3, -1, 6, 4, 3)
for j = 0, 3 do
    for i = 0, 5 do
        local sample = rng.noise2d(max, (i - 3) / 3, (j - 1) / 3)
        assert(grid:byte(j * 6 + i + 1) == math.floor(sample * 256))
    end
end
assert(texture.crop(grid, 6, 4, 3, 0, 3, 4) == rng.noise_grid(max, 0, -1, 3, 4, 3))
assert(#rng.noise_grid(42, min_coord, max_coord, 1, 1, 1) == 1)
rejects(rng.noise2d, 0, max_coord + 1, 0)
rejects(rng.noise2d, 0, min_coord - 0.5, 0)
rejects(rng.noise2d, 0, 0, max_coord + 0.5)
rejects(rng.noise2d, 0, 0, min_coord - 1)
rejects(rng.noise_grid, 0, 0, 0, 2, 2, 0)
rejects(rng.noise_grid, 0, 0, max_coord, 1, 2, 1)
assert(#rng.noise_grid(0, 0, 0, 257, 256, 65536) == 257 * 256)

local lut = string.rep("\255", 128) .. string.rep("\0", 128)
assert(data.bytes_map("", lut) == "")
assert(data.bytes_map(string.char(0, 127, 128, 255), lut) == "\255\255\0\0")
assert(data.bytes_count("", 255) == 0 and data.bytes_count(lut, 0) == 128)
local full = string.rep(lut, 256)
assert(data.bytes_map(full, lut) == string.rep("\0", 128) .. full:sub(1, -129))
rejects(data.bytes_count, 123, 1)
rejects(data.bytes_count, "", "1")
rejects(data.bytes_count, "", 256)
rejects(data.bytes_map, "", lut:sub(2))
assert(data.bytes_pack({}) == "")
assert(data.bytes_pack({0, 127, 128, 255}) == "\0\127\128\255")
local packed = {}
for i = 1, 65536 do packed[i] = (i - 1) % 256 end
assert(data.bytes_pack(packed) == string.rep(data.bytes_pack({unpack(packed, 1, 256)}), 256))
packed[65537] = 0
assert(data.bytes_pack(packed):sub(-2) == "\255\0")
rejects(data.bytes_pack, "12")
rejects(data.bytes_pack, {"1"})
rejects(data.bytes_pack, {0/0})
rejects(data.bytes_pack, {256})
rejects(data.bytes_pack, {-1})
rejects(data.bytes_pack, {1.5})

assert(texture.color(0) == 0 and texture.color(255) == 0)
assert(texture.color(string.byte("C")) == 0x38f5eb)
assert(texture.is_paint(string.byte("C")) and not texture.is_paint(0))
assert(texture.color(2) ~= 0 and not texture.is_paint(2))
assert(texture.resize("abcd", 2, 2, 1, 1) == "d")
assert(texture.resize("a\0", 2, 1, 3, 2) == "a\0\0a\0\0")
assert(texture.crop(full, 256, 256, 255, 255, 1, 1) == "\0")
rejects(texture.color, -1)
rejects(texture.resize, "a", 2, 1, 1, 1)
rejects(texture.resize, "a", 1, 1, 0, 1)
local wide = string.rep("a", 65536) .. "b"
assert(texture.resize("a", 1, 1, 65536, 1) == wide:sub(1, -2))
assert(texture.resize(wide, #wide, 1, #wide, 1) == wide)
assert(texture.crop(wide, #wide, 1, 65536, 0, 1, 1) == "b")
rejects(texture.resize, "a", 1, 1, 65536, 65536)
rejects(texture.crop, "ab", 2, 1, -1, 0, 1, 1)
rejects(texture.crop, "ab", 2, 1, 1, 0, 2, 1)
local sprite, cols, rows = texture.rows({".g.", "J\0g"}, ".")
assert(sprite == "\0g\0J\0g" and cols == 3 and rows == 2)
assert(texture.rows({".g.", "J\0g"}) == ".g.J\0g")
assert(texture.rows({string.rep("g", 32768), string.rep(".", 32768)}, ".") ==
       string.rep("g", 32768) .. string.rep("\0", 32768))
rejects(texture.rows, {})
rejects(texture.rows, {""})
rejects(texture.rows, {12})
rejects(texture.rows, {"abc", 123})
rejects(texture.rows, {"abc", "ab"})
rejects(texture.rows, {"abc"}, "")
rejects(texture.rows, {"abc"}, "..")
assert(texture.rows({wide, wide}) == wide .. wide)

assert(texture.index(0x38f5eb) == string.byte("C"))
assert(texture.index(0x38f5ea, 128) == string.byte("C"))
assert(texture.index(0x38f5eb, 127) == 0)
for i = 1, 255 do
    if texture.is_paint(i) then
        assert(texture.index(texture.color(i)) == i)
    end
end
rejects(texture.index, -1)
rejects(texture.index, 0x1000000)
rejects(texture.index, 0, 256)

assert(texture.count() == 0 and texture.at(1) == nil)
assert(texture.find("missing") == nil and texture.get(65535) == nil)
assert(texture.info("missing") == nil and not texture.remove(1))
rejects(function() texture.load = nil end)
rejects(texture.at, 0)
rejects(texture.request, 7)
rejects(texture.get, 1.5)
rejects(texture.find, "")
rejects(texture.add, "nul\0name", "J", 1, 1)
rejects(texture.add, ("n"):rep(64), "J", 1, 1)
rejects(texture.add, "id", "J", 1, 1, 0)
rejects(texture.add, "id", "J", 1, 1, 65536)
rejects(texture.add, "ink", "J\1", 2, 1)
rejects(texture.add, "ink", ".", 1, 1)
rejects(texture.add, "bad", "J", 2, 1)
rejects(texture.add, "large", "", 257, 256)
rejects(texture.add, "house", "J", 1, 1, 6)
rejects(texture.add, "sky", "J", 1, 1, 8)
rejects(texture.add, "flash", "J", 1, 1, 27)
assert(texture.count() == 0)
local pixels = data.bytes_map(grid, string.rep("b", 128) .. string.rep("g", 128))
local first = texture.add("patch", pixels, 6, 4)
assert(first == 1 and texture.find("patch") == first)
assert(texture.find("Patch") == nil)
local id, name, w, h = texture.info("patch")
assert(id == first and name == "patch" and w == 6 and h == 4)
local copy, width, height = texture.get(id)
assert(copy == pixels and width == w and height == h)
assert(texture.at(1) == id and texture.count() == 1)
rejects(texture.add, "patch", "J", 1, 1)
rejects(texture.add, "copy", "J", 1, 1, first)
assert(not texture.push(id))
assert(texture.remove(id) and not texture.remove("patch"))
assert(texture.info(first) == nil and copy == pixels)
rejects(texture.add, "patch", "J", 1, 1, first)
assert(texture.add("patch", "J", 1, 1) == first + 1)
local last = texture.add(("n"):rep(63), ("J\0"):rep(32768), 256, 256)
assert(last == 3 and #texture.get(last) == 65536)
assert(texture.remove("patch") and texture.at(1) == last)

-- Removing a live entry frees catalog space but never recycles an ID.
for i = 2, 4096 do texture.add("tile" .. i, "J", 1, 1) end
rejects(texture.add, "overflow", "J", 1, 1)
assert(texture.count() == 4096 and not texture.find("overflow"))
local tail = texture.at(4096)
assert(texture.remove(last) and texture.at(1) == tail)
local next_id = texture.add("overflow", "C", 1, 1)
assert(next_id > tail and texture.count() == 4096)
assert(texture.remove(next_id))

-- Exhaust presentation IDs, skipping the range reserved for view-local art.
for _ = 1, 65535 - 128 - next_id do
    local id = texture.add("temp", "J", 1, 1)
    assert(id < 0xf000 or id > 0xf07f)
    assert(texture.remove(id))
end
rejects(texture.add, "temp", "J", 1, 1)
assert(texture.count() == 4095 and texture.get(tail) == "J")

game.name = "Helper tests"

local function rejects(fn, ...)
    assert(not pcall(fn, ...))
end

assert(next(game.window) == nil)
rejects(function() game.window.cursor = "pointer" end)
assert(game.window.cursor == nil)

-- The linked libraries are ready at startup with native module lookup disabled.
assert(package.cpath == "" and require("utf8") == utf8)
local accent = "e" .. utf8.char(0x301)
local text = "猫" .. accent .. "!"
assert(utf8.len(text) == 4 and utf8.sub(text, 2, -2) == accent)
assert(utf8.offset(text, 2) == 4 and utf8.codepoint(text, 4) == 0x65)
assert(utf8.upper("café") == "CAFÉ")
assert(utf8.normalize_nfc(text) == "猫é!")
assert(utf8.isvalid("\0") and not game.valid_utf8("\0"))
assert(not utf8.isvalid("a\255") and utf8.invalidoffset("a\255") == 2)
local clusters = {}
for first, last in utf8.grapheme_indices(text) do
    clusters[#clusters + 1] = text:sub(first, last)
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

local template = game.template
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

rejects(function() game.random = nil end)
assert(game.clamp(-5, -1, 3) == -1 and game.clamp(7, 1, 2) == 2)
assert(game.clamp(1.25, 0, 3) == 1.25)
assert(game.lerp(8, 0, 0.25) == 6 and game.lerp(0, 8, 1) == 8)
assert(game.lerp(-1e308, 1e308, 0.5) == 0)
assert(game.trunc(-2.7) == -2 and game.trunc(2.7) == 2 and game.trunc(-0.5) == 0)
assert(game.trunc(1e308) == 1e308)
rejects(game.trunc, math.huge)
rejects(game.trunc, "2")
rejects(game.clamp, 0, 1, 0)
rejects(game.clamp, 0/0, 0, 1)
rejects(game.lerp, 0, math.huge, 0)
rejects(game.lerp, 0, 1, 1.1)
rejects(game.lerp, 0, 1, -0.1)

local max = "18446744073709551615"
local min_coord, max_coord = -2^31, 2^31 - 1
game.seed = game.seed_word(0, 0)
assert(game.seed == "16294208416658607535")
assert(game.seed_word(max, max) == "13029008266876403067")
assert(game.seed_xy(123, -1, min_coord) == game.seed_word(123, "9223372041149743103"))
assert(game.random(0, 0) * 2^53 == 7956156453446585)
assert(game.random_int(0, 0, 3) == 1 and game.random_int(0, 0, 1) == 0)
assert(game.random_int(max, max, max_coord) == 1550608759)
rejects(game.random_int, 0, 0, 0)
rejects(game.random_int, 0, 0, 1.5)
assert(game.random_int(0, 0, 2^53-1) == 184964832154816)
rejects(game.random_int, 0, 0, 2^53)
rejects(game.random_int, 0, 0, "2")
assert(game.random_bytes(0, 0, 0) == "")
assert(game.random_bytes(0, max, 2) == string.char(0, 0xe2))
local draws = game.random_bytes(game.seed, 3, 32)
for i = #draws, 1, -1 do
    assert(draws:byte(i) == math.floor(game.random(game.seed, i + 2) * 256))
end
rejects(game.random, "1\0", 0)
rejects(game.random, 2^53, 0)
rejects(game.random, 0, max .. "0")
rejects(game.random, 0, -1)
rejects(game.seed_word, 0)
rejects(game.seed_xy, 0, min_coord - 1, 0)
rejects(game.seed_xy, 0, 0, 1.5)
assert(game.random_bytes(max, 0, 65537):sub(-1) == game.random_bytes(max, 65536, 1))
rejects(game.random_bytes, max, 0, 2^31)

-- The full first draw modulo three is one, even though a Lua number
-- cannot represent the original 64-bit value exactly.
assert(game.random_grid(0, 0, 0, 1, 1, "abc") == "b")
local choices = "\0PPJ"
local patch = game.random_grid(max, -3, -1, 6, 4, choices)
assert(game.texture_crop(patch, 6, 4, 3, 0, 3, 4) ==
       game.random_grid(max, 0, -1, 3, 4, choices))
assert(game.random_grid(max, min_coord, max_coord, 3, 1, "\0") == "\0\0\0")
rejects(game.random_grid, 0, 0, 0, 1, 1, "")
assert(game.random_grid(0, 0, 0, 1, 1, 3):byte() == 1)
assert(game.random_grid(0, 0, 0, 1, 1, 85, 32):byte() == 22)
assert(game.random_grid(0, 0, 0, 1, 1, 256):byte() == 0xaf)
assert(game.random_grid(0, 0, 0, 1, 1, 256, 1):byte() == 1)
assert(game.random_grid(max, min_coord, max_coord, 1, 1, choices, nil, 2^53-1, 2^32) ==
       game.random_grid(max, -1, 0, 1, 1, choices))
local blocks = game.random_grid(max, -3, -4, 7, 8, choices, 32, 2, 3)
for y = 0, 7 do
    for x = 0, 6 do
        local bx, by = math.floor((x - 3) / 2), math.floor((y - 4) / 3)
        local sample = game.random_grid(max, bx, by, 1, 1, choices, 32)
        assert(blocks:byte(y * 7 + x + 1) == sample:byte())
    end
end
assert(game.random_grid(max, min_coord, max_coord, 1, 1, choices, nil, 65535, 65535) ==
       game.random_grid(max, math.floor(min_coord / 65535), math.floor(max_coord / 65535),
                        1, 1, choices))
rejects(game.random_grid, 0, 0, 0, 1, 1, 0)
rejects(game.random_grid, 0, 0, 0, 1, 1, 257)
rejects(game.random_grid, 0, 0, 0, 1, 1, 3, 0)
rejects(game.random_grid, 0, 0, 0, 1, 1, 3, 65)
rejects(game.random_grid, 0, 0, 0, 1, 1, 3, nil, 0)
assert(#game.random_grid(0, 0, 0, 1, 1, 3, nil, 65536) == 1)
rejects(game.random_grid, 0, 0, 0, 1, 1, 3, nil, nil, 1.5)
rejects(game.random_grid, max, max_coord, 0, 2, 1, choices)
rejects(game.random_grid, max, 0, max_coord, 1, 2, choices)
assert(#game.random_grid(max, 0, 0, 256, 257, choices) == 256 * 257)
rejects(game.random_grid, max, 0, 0, 65536, 65536, choices)

assert(game.noise2d(0, 0, 0) == game.random(0, 0))
local left = game.random(0, 4294967295)
local right = game.random(0, 0)
assert(math.abs(game.noise2d(0, -0.75, 0) - game.lerp(left, right, 0.15625)) < 1e-15)
assert(game.noise_grid(max, min_coord, max_coord, 1, 1, 2^32):byte() ==
       math.floor(game.noise2d(max, -0.5, max_coord / 2^32) * 256))
local grid = game.noise_grid(max, -3, -1, 6, 4, 3)
for j = 0, 3 do
    for i = 0, 5 do
        local sample = game.noise2d(max, (i - 3) / 3, (j - 1) / 3)
        assert(grid:byte(j * 6 + i + 1) == math.floor(sample * 256))
    end
end
assert(game.texture_crop(grid, 6, 4, 3, 0, 3, 4) == game.noise_grid(max, 0, -1, 3, 4, 3))
assert(#game.noise_grid(42, min_coord, max_coord, 1, 1, 1) == 1)
rejects(game.noise2d, 0, max_coord + 1, 0)
rejects(game.noise2d, 0, min_coord - 0.5, 0)
rejects(game.noise2d, 0, 0, max_coord + 0.5)
rejects(game.noise2d, 0, 0, min_coord - 1)
rejects(game.noise_grid, 0, 0, 0, 2, 2, 0)
rejects(game.noise_grid, 0, 0, max_coord, 1, 2, 1)
assert(#game.noise_grid(0, 0, 0, 257, 256, 65536) == 257 * 256)

local lut = string.rep("\255", 128) .. string.rep("\0", 128)
assert(game.bytes_map("", lut) == "")
assert(game.bytes_map(string.char(0, 127, 128, 255), lut) == "\255\255\0\0")
assert(game.bytes_count("", 255) == 0 and game.bytes_count(lut, 0) == 128)
local full = string.rep(lut, 256)
assert(game.bytes_map(full, lut) == string.rep("\0", 128) .. full:sub(1, -129))
rejects(game.bytes_count, 123, 1)
rejects(game.bytes_count, "", "1")
rejects(game.bytes_count, "", 256)
rejects(game.bytes_map, "", lut:sub(2))
assert(game.bytes_pack({}) == "")
assert(game.bytes_pack({0, 127, 128, 255}) == "\0\127\128\255")
local packed = {}
for i = 1, 65536 do packed[i] = (i - 1) % 256 end
assert(game.bytes_pack(packed) == string.rep(game.bytes_pack({unpack(packed, 1, 256)}), 256))
packed[65537] = 0
assert(game.bytes_pack(packed):sub(-2) == "\255\0")
rejects(game.bytes_pack, "12")
rejects(game.bytes_pack, {"1"})
rejects(game.bytes_pack, {0/0})
rejects(game.bytes_pack, {256})
rejects(game.bytes_pack, {-1})
rejects(game.bytes_pack, {1.5})

assert(game.texture_color(0) == 0 and game.texture_color(255) == 0)
assert(game.texture_color(string.byte("C")) == 0x38f5eb)
assert(game.texture_is_paint(string.byte("C")) and not game.texture_is_paint(0))
assert(game.texture_color(2) ~= 0 and not game.texture_is_paint(2))
assert(game.texture_resize("abcd", 2, 2, 1, 1) == "d")
assert(game.texture_resize("a\0", 2, 1, 3, 2) == "a\0\0a\0\0")
assert(game.texture_crop(full, 256, 256, 255, 255, 1, 1) == "\0")
rejects(game.texture_color, -1)
rejects(game.texture_resize, "a", 2, 1, 1, 1)
rejects(game.texture_resize, "a", 1, 1, 0, 1)
local wide = string.rep("a", 65536) .. "b"
assert(game.texture_resize("a", 1, 1, 65536, 1) == wide:sub(1, -2))
assert(game.texture_resize(wide, #wide, 1, #wide, 1) == wide)
assert(game.texture_crop(wide, #wide, 1, 65536, 0, 1, 1) == "b")
rejects(game.texture_resize, "a", 1, 1, 65536, 65536)
rejects(game.texture_crop, "ab", 2, 1, -1, 0, 1, 1)
rejects(game.texture_crop, "ab", 2, 1, 1, 0, 2, 1)
local sprite, cols, rows = game.texture_rows({".g.", "J\0g"}, ".")
assert(sprite == "\0g\0J\0g" and cols == 3 and rows == 2)
assert(game.texture_rows({".g.", "J\0g"}) == ".g.J\0g")
assert(game.texture_rows({string.rep("g", 32768), string.rep(".", 32768)}, ".") ==
       string.rep("g", 32768) .. string.rep("\0", 32768))
rejects(game.texture_rows, {})
rejects(game.texture_rows, {""})
rejects(game.texture_rows, {12})
rejects(game.texture_rows, {"abc", 123})
rejects(game.texture_rows, {"abc", "ab"})
rejects(game.texture_rows, {"abc"}, "")
rejects(game.texture_rows, {"abc"}, "..")
assert(game.texture_rows({wide, wide}) == wide .. wide)

assert(game.texture_index(0x38f5eb) == string.byte("C"))
assert(game.texture_index(0x38f5ea, 128) == string.byte("C"))
assert(game.texture_index(0x38f5eb, 127) == 0)
for i = 1, 255 do
    if game.texture_is_paint(i) then
        assert(game.texture_index(game.texture_color(i)) == i)
    end
end
rejects(game.texture_index, -1)
rejects(game.texture_index, 0x1000000)
rejects(game.texture_index, 0, 256)

assert(game.texture_count() == 0 and game.texture_at(1) == nil)
assert(game.texture_find("missing") == nil and game.texture_get(65535) == nil)
assert(game.texture_info("missing") == nil and not game.texture_remove(1))
rejects(function() game.texture_load = nil end)
rejects(game.texture_at, 0)
rejects(game.texture_request, 7)
rejects(game.texture_get, 1.5)
rejects(game.texture_find, "")
rejects(game.texture_add, "nul\0name", "J", 1, 1)
rejects(game.texture_add, ("n"):rep(64), "J", 1, 1)
rejects(game.texture_add, "id", "J", 1, 1, 0)
rejects(game.texture_add, "id", "J", 1, 1, 65536)
rejects(game.texture_add, "ink", "J\1", 2, 1)
rejects(game.texture_add, "ink", ".", 1, 1)
rejects(game.texture_add, "bad", "J", 2, 1)
rejects(game.texture_add, "large", "", 257, 256)
rejects(game.texture_add, "house", "J", 1, 1, 6)
rejects(game.texture_add, "sky", "J", 1, 1, 8)
rejects(game.texture_add, "flash", "J", 1, 1, 27)
assert(game.texture_count() == 0)
local pixels = game.bytes_map(grid, string.rep("b", 128) .. string.rep("g", 128))
local first = game.texture_add("patch", pixels, 6, 4)
assert(first == 1 and game.texture_find("patch") == first)
assert(game.texture_find("Patch") == nil)
local id, name, w, h = game.texture_info("patch")
assert(id == first and name == "patch" and w == 6 and h == 4)
local copy, width, height = game.texture_get(id)
assert(copy == pixels and width == w and height == h)
assert(game.texture_at(1) == id and game.texture_count() == 1)
rejects(game.texture_add, "patch", "J", 1, 1)
rejects(game.texture_add, "copy", "J", 1, 1, first)
assert(not game.texture_push(id))
assert(game.texture_remove(id) and not game.texture_remove("patch"))
assert(game.texture_info(first) == nil and copy == pixels)
rejects(game.texture_add, "patch", "J", 1, 1, first)
assert(game.texture_add("patch", "J", 1, 1) == first + 1)
local last = game.texture_add(("n"):rep(63), ("J\0"):rep(32768), 256, 256)
assert(last == 3 and #game.texture_get(last) == 65536)
assert(game.texture_remove("patch") and game.texture_at(1) == last)

-- Removing a live entry frees catalog space but never recycles an ID.
for i = 2, 4096 do game.texture_add("tile" .. i, "J", 1, 1) end
rejects(game.texture_add, "overflow", "J", 1, 1)
assert(game.texture_count() == 4096 and not game.texture_find("overflow"))
local tail = game.texture_at(4096)
assert(game.texture_remove(last) and game.texture_at(1) == tail)
local next_id = game.texture_add("overflow", "C", 1, 1)
assert(next_id > tail and game.texture_count() == 4096)
assert(game.texture_remove(next_id))

-- Exhaust presentation IDs, skipping the range reserved for view-local art.
for _ = 1, 65535 - 128 - next_id do
    local id = game.texture_add("temp", "J", 1, 1)
    assert(id < 0xf000 or id > 0xf07f)
    assert(game.texture_remove(id))
end
rejects(game.texture_add, "temp", "J", 1, 1)
assert(game.texture_count() == 4095 and game.texture_get(tail) == "J")

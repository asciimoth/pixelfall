game.name = "Helper tests"

local function rejects(fn, ...)
    assert(not pcall(fn, ...))
end

rejects(function() game.random = nil end)
assert(game.clamp(-5, -1, 3) == -1 and game.clamp(7, 1, 2) == 2)
assert(game.clamp(1.25, 0, 3) == 1.25)
assert(game.lerp(8, 0, 0.25) == 6 and game.lerp(0, 8, 1) == 8)
assert(game.lerp(-1e308, 1e308, 0.5) == 0)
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
rejects(game.random_bytes, max, 0, 65537)

assert(game.noise2d(0, 0, 0) == game.random(0, 0))
local left = game.random(0, 4294967295)
local right = game.random(0, 0)
assert(math.abs(game.noise2d(0, -0.75, 0) - game.lerp(left, right, 0.15625)) < 1e-15)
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
rejects(game.noise_grid, 0, 0, 0, 257, 256, 1)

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
rejects(game.texture_resize, "a", 1, 1, 65536, 1)
rejects(game.texture_crop, "ab", 2, 1, -1, 0, 1, 1)
rejects(game.texture_crop, "ab", 2, 1, 1, 0, 2, 1)

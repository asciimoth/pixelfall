local function check(c, x, y, rgb, alpha)
    local r, a = c:get(x, y)
    assert(r == rgb and a == alpha, string.format("(%d,%d) got %06x/%d, expected %06x/%d",
        x, y, r, a, rgb, alpha))
end
local function rejects(...)
    assert(not pcall(...))
end

rejects(game.canvas, 0, 1)
rejects(game.canvas, 65535, 65535)
rejects(game.canvas, 2.5, 4)
rejects(game.canvas_rgba, "abc", 1, 1)
rejects(game.canvas_indexed, "\1", 1, 1)
rejects(game.canvas_load, "../chat/caps.png")
rejects(game.canvas_load, "init.lua")
local caps = game.canvas_load("caps.png")
assert(caps:indexed() == game.texture_read("caps.png"))
local bytes = string.char(1, 2, 3, 127, 4, 5, 6, 128)
local pair = game.canvas_rgba(bytes, 2, 1)
check(pair, 1, 0, 0x040506, 128)
assert(pair:rgba() == bytes)
assert(pair:indexed() == string.char(0, game.texture_index(0x040506)))
local ink = game.canvas_indexed("g\0PS", 2, 2)
assert(ink:indexed() == "g\0PS")
if game.lobby.role == "host" then
    local asset = game.image(ink:indexed())
    ink:fill()
    assert(game.canvas_indexed(asset:pixels()):indexed() == "g\0PS")
end

local c = game.canvas(9, 7)
local w, h = c:size()
assert(w == 9 and h == 7)
check(c, 0, 0, 0, 0)
rejects(c.get, c, -1, 0)
rejects(c.fill, c, 0, 256)
rejects(c.line, c, 0, 0, 2^31, 0, 1)
rejects(c.rect, c, 0, 0, -1, 4, 1)
rejects(c.arc, c, 1, 1, -1, 0, 1, 1)
rejects(c.arc, c, 1, 1, 2, math.huge, 1, 1)
rejects(c.arc, c, 1, 1, 2, 0, 0/0, 1)
rejects(c.arc, c, 1, 1, 2, 0, -7, 1)
rejects(c.arc, c, 1, 1, 2, 0, 1, 1, nil, 0)
rejects(c.arc, c, 1, 1, 2, 0, 1, 1, nil, 1.5)
rejects(c.diamond, c, 1, 1, "1", 1, 0, 1)
rejects(c.diamond, c, 1, 1, 1, 65536, 0, 1)
rejects(c.diamond, c, 1, 1, 1, 1, 0, 1, nil, 0)
rejects(c.crop, c, 1, 2, 9, 1)
rejects(c.blit, c, pair, 0, 0, nil, "copy", 1, 0, 2, 1)
rejects(c.blit, c, pair, 0, 0, nil, "bad")
rejects(c.ramp, c, {1, -1})
rejects(c.ramp, c, {0, 1, [999] = 3})
rejects(c.hsv, c, 0, 0/0)
rejects(c.noise, c, 0, 0)
rejects(c.blur, c, 128)
rejects(c.blur, c, 1, false)
rejects(c.blur, c, 0, pair)
c:arc(4, 3, 3, 0, 0, 1)
assert(c:rgba() == string.rep("\0", w*h*4))
-- A reverse stroke must erase every pixel, including halfway ties.
for dx = -6, 6 do
    for dy = -5, 5 do
        local x, y = 4+dx, 3+dy
        c:line(4, 3, x, y, 0xffffff)
        c:line(x, y, 4, 3, 0, 0)
        assert(c:rgba() == string.rep("\0", w*h*4))
    end
end
-- Positive sweeps run clockwise from the right. A full turn with four
-- segments should cover the same pixels as a diamond outline.
local pi = math.pi
c:arc(4, 3, 3, 0, pi/2, 2, 91)
check(c, 7, 3, 2, 91)
check(c, 4, 6, 2, 91)
check(c, 4, 0, 0, 0)
check(c, 4, 3, 0, 0)
c:arc(4, 3, 3, 0, -pi/2, 3)
check(c, 4, 0, 3, 255)
c:fill()
c:arc(4, 3, 3, 0, 2*pi, 1, nil, 4)
c:diamond(4, 3, 3, 3, 0, 0, 0, true)
assert(c:rgba() == string.rep("\0", w*h*4))
-- Reducing the start modulo a turn would shift this endpoint by one pixel.
local expected = game.canvas(w, h)
expected:line(1, 3, 4+math.floor(3*math.cos(3*pi+pi/3)+0.5), 0, 1)
c:arc(4, 3, 3, 3*pi, pi/3, 1, nil, 1)
assert(c:rgba() == expected:rgba())
c:fill()
-- Even when adding a turn to the start would round back to the start,
-- the arc still has to cover all four sides of the center.
c:arc(4, 3, 3, 1e30, 2*pi, 6, nil, 4)
local angle = math.atan2(math.sin(1e30), math.cos(1e30))
expected:fill()
expected:diamond(4, 3, 3, 3, angle, 6, nil, true)
assert(c:rgba() == expected:rgba())
c:fill()
c:arc(4, 3, 0, 0, pi, 7)
check(c, 4, 3, 7, 255)
c:diamond(4, 3, 0, 0, 0, 0, 0)
assert(c:rgba() == string.rep("\0", w*h*4))

-- Rotating equal radii by 45 degrees gives an axis-aligned square.
c:diamond(4, 3, 2.8, 2.8, pi/4, 1, 100)
c:diamond(4, 3, 2.8, 2.8, pi/4, 2, 120, true)
expected:fill()
expected:rect(2, 1, 5, 5, 1, 100)
expected:rect(2, 1, 5, 5, 2, 120, true)
assert(c:rgba() == expected:rgba())
c:fill()
c:clip(4, 0, 5, 7)
c:diamond(4, 3, 3, 2, pi/2, 3)
check(c, 4, 0, 3, 255)
check(c, 6, 3, 3, 255)
check(c, 3, 3, 0, 0)
c:arc(4, 3, 3, 0, -2*pi, 4)
check(c, 1, 3, 0, 0)
check(c, 7, 3, 4, 255)
c:fill()
c:clip(2, 1, 5, 4)
c:rect(0, 0, 9, 7, 1, nil, true)
check(c, 2, 1, 0, 0)
c:line(4, -1000000, 4, 1000000, 1)
c:flood(3, 2, 2)
check(c, 4, 4, 1, 255)
check(c, 2, 1, 2, 255)
check(c, 1, 1, 0, 0)
check(c, 5, 1, 0, 0)
c:clip()
c:circle(4, 3, 3, 4)
c:circle(4, 3, 3, 5, 100, true)
check(c, 4, 3, 4, 255)
check(c, 4, 0, 5, 100)
c:clip(50, 50, 20, 20)
local original = c:rgba()
c:fill()
c:blur(1)
c:noise(7, 8, 3)
assert(c:rgba() == original)
c:clip()
c:fill()
c:line(1, 1, 1, 1, 3)
c:outline(4)
check(c, 0, 1, 4, 255)
check(c, 0, 0, 0, 0)
check(c, 3, 1, 0, 0)
c:fill()
c:point(1, 1, 0xff0000)
c:clip(1, 1, 1, 1)
c:blur(1)
check(c, 1, 1, 0xff0000, 28)
check(c, 0, 0, 0, 0)
c:clip()
c:blur(127)
check(c, 8, 6, 0xff0000, 0)

local a, b = game.canvas(1, 1, 0xff, 128), game.canvas(1, 1, 0xff0000, 128)
a:blit(b, 0, 0)
check(a, 0, 0, 0xaa0055, 192)
a:blit(b, 0, 0, 128, "copy")
check(a, 0, 0, 0xff0000, 64)
a:blit(b, 0, 0, nil, "mask")
check(a, 0, 0, 0xff0000, 32)
a:blit(b, 0, 0, nil, "erase")
check(a, 0, 0, 0xff0000, 16)
a:blit(pair, -1, 0, nil, "copy")
check(a, 0, 0, 0x040506, 128)

-- Compare in-place overlap against separate immutable source pixels.
local pixels = game.random_bytes(42, 0, 9*7*4)
local source = game.canvas_rgba(pixels, 9, 7)
for _, mode in ipairs({"over", "copy", "mask", "erase"}) do
    for y = -1, 2 do
        for x = -1, 2 do
            local inplace = source:crop(0, 0, 9, 7)
            local copy = source:crop(0, 0, 9, 7)
            inplace:blit(inplace, x, y, 255, mode, 1, 1, 8, 6)
            copy:blit(source, x, y, 255, mode, 1, 1, 8, 6)
            assert(copy:rgba() == inplace:rgba())
        end
    end
end

c:gradient(0, 0xffffff, true)
check(c, 4, 0, 0x808080, 255)
c:ramp({0, 0xff0000}, true)
check(c, 4, 0, 0, 255)
check(c, 4, 1, 0xff0000, 255)
c:hsv(120)
check(c, 8, 0, 0x00ff00, 255)
c:hsv(-120, 0, 0.5)
check(c:resize(2, 1), 1, 0, 0x808080, 255)
c:noise("18446744073709551615", 5, 3, -4, -2)
local right = game.canvas(6, 7)
right:noise("18446744073709551615", 5, 3, -1, -2)
assert(c:crop(3, 0, 6, 7):rgba() == right:rgba())
c:noise(7, 4)
assert(c:get(0,0) == math.floor(game.noise2d(7, 0, 0)*256)*0x010101)
c:fill()
c:text(0, 0, "a", 0xff, 128)
check(c, 1, 0, 0xff, 128)
rejects(c.text, c, 0, 0, "a\0", 0)

function game.on_window()
    local font = game.pixel_font("caps.png", "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789?!.:", 6, 8)
    local symbol = game.font("symbols.ttf")
    local label = game.layout("A", 8, nil, font)
    for _, layout in ipairs({label, game.layout(utf8.char(0xe000), 14, nil, symbol)}) do
        local target = game.canvas(32, 32)
        target:label(0, 0, layout, 0xffffff)
        assert(target:rgba() ~= string.rep("\0", 4096))
    end
    function outside_window() c:label(0, 0, label, 0) end
end

local mirrored = pair:transform("flip_x")
check(mirrored, 0, 0, 0x040506, 128)
assert(mirrored:rgba() == pair:transform("half"):rgba())
local vertical = pair:transform("cw")
check(vertical, 0, 1, 0x040506, 128)
assert(vertical:transform("ccw"):rgba() == bytes)
assert(vertical:transform("flip_y"):transform("cw"):rgba() == bytes)
rejects(pair.transform, pair, "cw\0")
local mask = game.canvas(1, 1, 0x808080, 128)
mask:luma_mask()
check(mask, 0, 0, 0x808080, 64)
local solid = game.canvas(1, 1, 0xff)
solid:blit(b, 0, 0)
check(solid, 0, 0, 0x80007f, 255)

-- A slow, direct box average checks both rolling windows and edge counts.
local function channel(rgb, shift)
    return math.floor(rgb / 2^shift) % 256
end
for _, radius in ipairs({1, 2, 5}) do
    local target = source:crop(0, 0, 9, 7)
    target:clip(1, 2, 8, 5)
    target:blur(radius)
    for y = 0, 6 do
        for x = 0, 8 do
            if x < 1 or y < 2 then
                check(target, x, y, source:get(x, y))
            else
                local r, g, b, a, count = 0, 0, 0, 0, 0
                for j = math.max(0, y-radius), math.min(6, y+radius) do
                    for i = math.max(0, x-radius), math.min(8, x+radius) do
                        local rgb, weight = source:get(i, j)
                        r = r + channel(rgb, 16)*weight
                        g = g + channel(rgb, 8)*weight
                        b = b + channel(rgb, 0)*weight
                        a, count = a+weight, count+1
                    end
                end
                local function mean(v) return math.floor(v/a+0.5) end
                check(target, x, y, mean(r)*65536 + mean(g)*256 + mean(b), math.floor(a/count+0.5))
            end
        end
    end
end

-- A narrow interior clip exercises nonzero column offsets and row reuse.
local full = source:crop(0, 0, 9, 7)
full:blur(1)
local strip = source:crop(0, 0, 9, 7)
strip:clip(4, 1, 2, 6)
strip:blur(1, strip)
assert(strip:crop(4, 1, 2, 6):rgba() == full:crop(4, 1, 2, 6):rgba())
check(strip, 3, 2, source:get(3, 2))
-- A separate source reads across both clips. Radius zero copies even
-- transparent RGB, while pixels outside the destination clip stay intact.
source:clip(0, 0, 0, 0)
local dst = game.canvas(9, 7, 0x123456)
dst:clip(4, 1, 2, 6)
dst:blur(1, source)
assert(dst:crop(4, 1, 2, 6):rgba() == full:crop(4, 1, 2, 6):rgba())
check(dst, 3, 2, 0x123456, 255)
assert(source:rgba() == pixels)
source:clip()
source:point(4, 1, 0xabcdef, 0)
dst:blur(0, source)
assert(dst:crop(4, 1, 2, 6):rgba() == source:crop(4, 1, 2, 6):rgba())
check(dst, 3, 2, 0x123456, 255)
for _, horizontal in ipairs({true, false}) do
    full:gradient(0xff0000, 0x0000ff, horizontal)
    strip:gradient(0xff0000, 0x0000ff, horizontal)
    assert(strip:crop(4, 1, 2, 6):rgba() == full:crop(4, 1, 2, 6):rgba())
    check(strip, 3, 2, source:get(3, 2))
end

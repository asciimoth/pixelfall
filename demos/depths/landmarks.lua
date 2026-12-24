-- Build these indexed material stamps once. C clips them at each chunk edge.
local art = {}

function art.pine(seed, height)
    local c = game.canvas(47, 90)
    c:rect(21, 0, 5, 90, 0x46283c)
    c:rect(24, 0, 2, 90, 0xc36a40)
    for i = 6, 1, -1 do
        local top = (i-1)*9
        for j = 0, i*2+13 do
            local w = math.floor(j * 0.72)
            local r = game.random_int(seed, top+j, 4)
            local y = top+j
            c:line(23-w-r, y, 23+w, y, 0x235454)
            c:line(23-w, y, 23+math.floor(w/2), y, 0x428269)
            if j%4 ~= 0 then c:line(23-w-r, y, 23-w+1, y, 0x96c766) end
        end
    end
    return game.image(c:resize(47, height):indexed())
end

function art.bridge()
    local c = game.canvas(192, 135)
    for i = 0, 1 do
        local edge, sign = 21 + i*150, 1 - i*2
        c:rect(edge-4, 2, 9, 86, 0x46283c)
        c:rect(edge-2, 2, 4, 86, 0xc36a40)
        for j = 0, 52 do
            local x = edge + sign*j
            c:line(x, 37, x, 37 + math.floor((52-j)^2/68), 0x824038)
            c:point(x, 37 + math.floor((52-j)^2/68), 0xffbd68)
        end
        for j = 0, 7 do
            local x = edge + sign * (6 + j*5)
            local top = 37 + math.floor((46-j*5)^2/68)
            local h = math.floor(3*(9-j) + (j%3)*8)
            c:rect(x, top, 2, h, 0x235454)
            c:line(x, top, x, top+h, 0x428269)
            c:diamond(x, top+h, 1, 3, 0, 0x96c766)
        end
        c:rect(edge-6, 8, 13, 3, 0xffb338)
        c:diamond(edge, 5, 4, 5, 0, 0xfff6b0)
    end
    for x = 0, 191, 8 do
        if x < 96 or x > 120 then
            c:rect(x, 30, 8, 8, 0x824038)
            c:rect(x, 30, 7, 6, 0xc36a40)
            c:rect(x, 30, 7, 1, 0xffe5ac)
        end
    end
    return game.image(c:indexed())
end

-- Sweep overlapping circles along a route once at setup. The ink is a
-- stencil for air. Native image layers carve only the intersecting spans.
function art.passage(layers, points)
    local left, top, right, bottom = points[1][1], points[1][2], points[1][1], points[1][2]
    for _, p in ipairs(points) do
        left, top = math.min(left, p[1]-p[3]), math.min(top, p[2]-p[3])
        right, bottom = math.max(right, p[1]+p[3]), math.max(bottom, p[2]+p[3])
    end
    local c = game.canvas(right-left+1, bottom-top+1)
    for i = 2, #points do
        local a, b = points[i-1], points[i]
        local steps = math.ceil(math.max(math.abs(b[1]-a[1]), math.abs(b[2]-a[2])) / 3)
        for j = 0, steps do
            local function sample(k)
                return a[k] + math.floor((b[k]-a[k])*j/steps)
            end
            c:circle(sample(1)-left, sample(2)-top, sample(3), 0xffffff)
        end
    end
    layers[#layers+1] = {kind="image", x=left, y=top, source=game.image(c:indexed()), material="air"}
end

function art.banner()
    return game.image(game.texture_rows({
        "bbhhhhhhbb",
        ".GrrrrrrG.",
        ".GrRRRRrG.",
        ".GrRGGRrG.",
        ".GrhYYhrG.",
        ".GrhYYhrG.",
        ".GrRGGRrG.",
        ".GrRRRRrG.",
        ".GrRRRRrG.",
        ".GrRRRRrG.",
        "..GrRRrG..",
        "...GrrG...",
        "....GG....",
    }, "."))
end

function art.forge()
    local c = game.canvas(576, 145)
    for i = 0, 5 do
        local x = 96*i
        for j = 0, 95 do
            local drop = math.floor((j-48)^2 / 48)
            c:rect(x+j, 20, 1, 16+drop, 0x46283c)
            c:rect(x+j, 27+drop, 1, 8, 0x824038)
            c:rect(x+j, 27+drop, 1, 2, 0xde5140)
            c:rect(x+j, 35+drop, 1, 1, 0xffb338)
        end
        c:rect(x, 20, 96, 3, 0xffbd68)
        c:rect(x+39, 3, 18, 17, 0x824038)
        c:rect(x+41, 5, 14, 15, 0xff824a)
        c:rect(x+44, 8, 8, 12, 0xfff6b0)
        for j = 0, 2 do c:rect(x+42+5*j, 5, 2, 15, 0x46283c) end
    end
    for x = 96, 480, 96 do
        c:rect(x-7, 39, 14, 106, 0x46283c)
        c:rect(x-5, 39, 4, 106, 0x824038)
        for y = 44, 134, 30 do
            c:rect(x-9, y, 18, 8, 0x824038)
            c:rect(x-9, y, 18, 2, 0xffbd68)
            c:diamond(x, y+4, 4, 4, 0, 0xff824a)
        end
    end
    return game.image(c:indexed())
end

-- Cyan pixels become actual water using an image palette.
function art.reef(seed)
    local c = game.canvas(320, 128)
    for x = 0, 319 do
        local edge = math.abs(x - 160)
        local depth = 72 - math.floor((edge/17)^2)
        local rough = game.random_int(seed, math.floor(x/6), 26)
        c:rect(x, 28+depth, 1, 9+rough, 0x475775)
        c:rect(x, 28+depth, 1, 9+math.floor(rough/2), 0x85acc9)
        c:rect(x, 28+depth, 1, 3, 0xe1faff)
        if depth > 0 then c:rect(x, 28, 1, depth, 0x38f5eb) end
    end
    for i = 1, 16 do
        local x = i < 9 and i*9 or 320-(i-8)*9
        local h = 8 + game.random_int(seed, 90+i, 23)
        local y = math.floor(46 - (math.abs(x-160)/25)^2)
        c:diamond(x, y, 7, h, 0, 0x85acc9)
        c:line(x, y-h, x, y+h, 0xe1faff)
    end
    return game.image(c:indexed())
end

return art

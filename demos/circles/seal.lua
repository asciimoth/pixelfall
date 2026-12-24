-- Build one seal from a decimal seed. The renderer takes elapsed seconds, a palette
-- offset and optional seconds since casting. Each draw overwrites the same layers.
local layout = require("layout")
local cos, sin, floor = math.cos, math.sin, math.floor
local tau = 2 * math.pi
local white = 0xfffbea
local palettes = {
    -- Shadow, bloom, filigree, bright lines, contrasting ink.
    {0x3412a0, 0xab32ff, 0xbb7aff, 0xf2ccff, 0xff94c6},
    {0x042c87, 0x007dff, 0x679aff, 0xb5edff, 0xc8a2ff},
    {0x00535c, 0x02ed92, 0x30d5ad, 0xa5ffdc, 0xffed7e},
    {0x97073d, 0xff216a, 0xfd6884, 0xffc8cd, 0xffb863},
    {0x92192a, 0xff6505, 0xff9448, 0xffea93, 0xff7460},
    {0x1035ab, 0x00ccff, 0x38c3ff, 0x9efcff, 0xffd895},
}

-- Each rune has a stem and two branches. The digits are points on a 3 by 3 grid.
local tops = {"415", "315", "245", "426", "135", "153", "243", "126"}
local feet = {"587", "579", "596", "489", "759", "478", "687", "698"}

return function(seed, small)
    local function pick(i, bound)
        return game.random_int(seed, i, bound)
    end
    local plan = layout(seed)
    local pattern, palette, emblem = pick(1, 4), pick(2, #palettes), pick(3, 6)
    local spin = (pick(7, 2) == 0 and 1 or -1) * (0.09 + pick(8, 8)/100)
    local sparks = {}
    if not small then
        local index = 10
        for _, band in ipairs(plan.bands) do
            band.runes = {}
            for i = 1, band.marks do
                band.runes[i] = tops[1+pick(index, #tops)] .. feet[1+pick(index+1, #feet)]
                index = index+2
            end
        end
        for i = 1, 72 do
            sparks[i] = {angle=tau*game.random(seed, 120+i), phase=game.random(seed, 200+i),
                         speed=0.1 + game.random(seed, 300+i)*0.3}
        end
    end

    local scale = small and 1/3 or 1
    local center = small and 58 or 176
    local size = 2*center + 1
    local ink, glow = game.canvas(size, size), game.canvas(size, size)
    local halo = not small and game.canvas(size, size)
    local function round(v)
        return floor(v*scale + 0.5)
    end

    -- Radius and tangent offset in the local frame of a spoke.
    local function point(r, angle, offset)
        local x, y = cos(angle), sin(angle)
        return center + round(r*x - (offset or 0)*y), center + round(r*y + (offset or 0)*x)
    end

    local function ring_at(x, y, r, color)
        ink:circle(x, y, round(r), color, nil, true)
    end

    local function ring(r, color)
        ring_at(center, center, r, color)
    end

    local function spoke(r, a, length, color)
        local x, y = point(r, a)
        local u, v = point(r+length, a)
        ink:line(x, y, u, v, color)
    end

    local function arc(r, start, sweep, color)
        -- Keep the same facets in the full seal and its miniature.
        ink:arc(center, center, r*scale, start, sweep, color, nil, math.ceil(r*sweep/7))
    end

    local function jewel(x, y, a, length, width, color)
        ink:diamond(x, y, length*scale, width*scale, a, color, nil, true)
    end

    local function rune(code, a, color)
        local x, y = point(131, a)
        local u, v = point(121, a)
        ink:line(x, y, u, v, color)
        for j = 1, 6 do
            local k = code:byte(j) - string.byte("1")
            u, v = point(131 - 5*floor(k/3), a, (k%3-1)*3)
            if j ~= 1 and j ~= 4 then ink:line(x, y, u, v, color) end
            x, y = u, v
        end
    end

    local function moon(x, y, size, color)
        ink:circle(x, y, round(size), color)
        ink:circle(x+round(size*0.4), y-round(size*0.2), round(size*0.87), 0, 0)
        jewel(x+round(size*0.5), y, 0, size*0.18, size*0.4, white)
    end

    local function satellite(x, y, s, symbol, angle, dim, bright, accent)
        ink:circle(x, y, round(s+1), 0, 0)
        ring_at(x, y, s, bright)
        if s > 16 then ring_at(x, y, s-4, dim) end
        if s < 8 then
            ink:circle(x, y, round(2), white)
        elseif symbol == 1 then
            moon(x, y, s*0.6, accent)
        elseif symbol == 2 then
            ink:arc(x, y, s*0.7*scale, angle, tau, accent, nil, 3)
            ink:circle(x, y, round(1), white)
        elseif symbol == 3 then
            jewel(x, y, angle, s*0.72, s*0.4, accent)
            jewel(x, y, angle, s*0.22, s*0.62, white)
        else
            ring_at(x, y, s*0.46, accent)
            jewel(x, y, angle, s*0.75, s*0.15, bright)
        end
    end

    local function border(angle, dim, bright, accent)
        ring(115, dim)
        for _, band in ipairs(plan.bands) do
            local a, sweep = angle+band.start, band.sweep
            local rim = band.ornament == 1 and 144 or 138
            arc(rim, a, sweep, bright)
            if not small then
                arc(117, a, sweep, bright)
                arc(135, a, sweep, dim)
                for j = 1, band.marks do
                    local b = a+sweep*(j-0.5)/band.marks
                    if band.ornament == 1 then
                        local x, y = point(126, b)
                        jewel(x, y, b, 6, 5, dim)
                        ink:circle(x, y, 2, accent)
                    else
                        rune(band.runes[j], b, bright)
                    end
                end
            end
            if band.ornament == 2 then
                arc(148, a+0.06, sweep*0.7, dim)
                local x, y = point(148, a+0.06)
                ink:circle(x, y, round(3), accent)
            else
                for j = 1, band.marks do
                    local b = a+sweep*j/(band.marks+1)
                    spoke(rim+4, b, 2+j%4, j%4 == 0 and accent or dim)
                end
            end
            local b = angle+band.marker
            if band.seal then
                local x, y = point(117+band.seal, b)
                satellite(x, y, band.seal, band.symbol, b, dim, bright, accent)
            else
                local x, y = point(138, b)
                jewel(x, y, b, band.height, math.min(band.width, 6), bright)
                spoke(124, b, 18+band.height, accent)
                if band.width > 6 then
                    jewel(x, y, b, 7, band.width, dim)
                end
            end
        end
    end

    local function figure(angle, cx, cy, dim, bright, accent)
        local nodes = plan.nodes
        for _, node in ipairs(nodes) do
            node.x, node.y = point(node.r, angle+node.angle)
        end
        for i, node in ipairs(nodes) do
            local x, y = node.x, node.y
            local next_node = nodes[i%#nodes+1]
            local u, v = next_node.x, next_node.y
            -- Draw an unfinished orbit into the larger gaps between satellites.
            if node.sweep and pattern ~= 1 then
                local a = angle+node.angle
                local ex, ey = point(node.r, a+node.sweep)
                arc(node.r, a, node.sweep, dim)
                ring_at(ex, ey, 4, bright)
                ink:circle(ex, ey, round(1), accent)
                if node.branch ~= 2 then ink:line(ex, ey, cx, cy, accent) end
            end
            if pattern == 0 then
                -- Close a few triangles across the constellation.
                local target = nodes[(i+node.branch)%#nodes+1]
                ink:line(x, y, u, v, dim)
                ink:line(x, y, target.x, target.y, bright)
                if node.branch == 3 then
                    local px, py = point(node.r-8, angle+node.angle)
                    local qx, qy = point(target.r-8, angle+target.angle)
                    ink:line(px, py, qx, qy, dim)
                end
                if node.branch == 1 then ink:line(cx, cy, x, y, accent) end
            elseif pattern == 1 then
                -- Circles with the satellite and the displaced heart as endpoints.
                local dx, dy = x-cx, y-cy
                local r = floor(math.sqrt(dx*dx+dy*dy)/2+0.5)
                local mx, my = floor((x+cx)/2), floor((y+cy)/2)
                ink:circle(mx, my, r, bright, nil, true)
                if node.branch == 1 then ink:circle(mx, my, r-round(5), dim, nil, true)
                else ink:line(x, y, u, v, accent) end
            elseif pattern == 2 then
                local a = angle+node.angle
                local px, py = point(node.r*0.71, a+node.bend*0.6)
                ink:line(x, y, px, py, bright)
                ink:line(px, py, cx, cy, dim)
                ink:line(x, y, cx, cy, bright)
                if node.branch ~= 1 then ink:line(px, py, u, v, accent) end
            else
                -- Wind each ribbon toward the heart with its own length and pitch.
                for k = 1, 2 do
                    local px, py = x, y
                    for j = 1, 16 do
                        local t = j/16
                        local a = angle+node.angle+node.bend*2*(k == 1 and t or t*t)
                        local qx, qy = point(node.r, a)
                        local ex, ey = floor(qx+(cx-qx)*t), floor(qy+(cy-qy)*t)
                        ink:line(px, py, ex, ey, k == 1 and bright or dim)
                        px, py = ex, ey
                    end
                end
                if node.branch ~= 3 then ink:line(x, y, u, v, accent) end
            end
        end
        for _, node in ipairs(nodes) do
            satellite(node.x, node.y, node.size, node.symbol, angle+node.angle, dim, bright, accent)
        end
    end

    local function heart(x, y, angle, dim, bright, accent)
        local core = plan.core
        ink:circle(x, y, round(core+3), 0, 0)
        ring_at(x, y, core+2, dim)
        ring_at(x, y, core-2, bright)
        if emblem == 0 then
            moon(x, y, 18, accent)
        elseif emblem == 1 then
            jewel(x, y, 0, 20, 12, accent)
            ring_at(x, y, 9, bright)
            jewel(x, y, 0, 3, 7, white)
        elseif emblem == 5 then
            for i = 1, 8 do
                local a = i*tau/8 + angle
                jewel(x+round(12*cos(a)), y+round(12*sin(a)), a, i%2 == 0 and 10 or 6, 3, accent)
            end
            ink:circle(x, y, round(5), white)
        elseif emblem == 3 then
            jewel(x, y, 0, 11, 21, bright)
            jewel(x, y, 0, 6, 16, accent)
            jewel(x, y, 0, 19, 2, white)
        else
            -- Trace a sigil from the first five satellites.
            local u, v = x, y-round(17)
            ring_at(u, v, 4, accent)
            for i = 1, 4 do
                local node = plan.nodes[i+1]
                local side = i%2 == 0 and 1 or -1
                local px = x+side*round(node.size)
                local py = y+round(i*8-14)
                if node.branch == 1 then px = x end
                if i == 4 then px = x+side*round(node.size/2) end
                ink:line(u, v, px, py, bright)
                if i == 2 or node.branch == 3 then
                    ink:line(px, py, px+side*round(4), py-round(7), accent)
                end
                u, v = px, py
            end
            jewel(u, v, 0, 3, 5, white)
            if emblem == 2 then ring_at(x, y, 12, dim) end
        end
    end

    return function(t, shift, cast)
        local p = palettes[1+(palette+shift)%#palettes]
        local dim, bright, accent = p[3], p[4], p[5]
        local angle = t*spin
        ink:fill()
        border(-angle*0.6 - tau/4, dim, bright, accent)
        local cx, cy = point(-plan.offset, angle+plan.nodes[1].angle)
        figure(angle, cx, cy, dim, bright, accent)
        heart(cx, cy, -2*angle, dim, bright, accent)

        -- Gather light, then send a wave through the inscription.
        local wave = cast and cast < 1.4 and math.abs(cast-0.6)*210
        if wave then
            ring(wave, white)
            ring(wave+4, bright)
        end
        for i, spark in ipairs(sparks) do
            local phase = (spark.phase + t*spark.speed) % 1
            local a = spark.angle - angle
            local r = wave and wave + phase*20-10 or 40+phase*127
            local x, y = point(r, a)
            if wave then
                spoke(r, a, -10, bright)
            elseif i%6 == 0 then
                local length = floor(sin(phase*tau/2)*4)
                ink:line(x-length, y, x+length, y, bright)
                ink:line(x, y-length, x, y+length, bright)
            end
            ink:point(x, y, white)
        end

        glow:blur(small and 1 or 2, ink)
        glow:ramp({p[1], p[1], p[2]})
        if halo then halo:blur(8, glow) end
        return ink, glow, halo
    end
end

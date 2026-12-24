-- Plan the seal in full-size pixels so the preview and the moving seal agree.
local tau = 2 * math.pi

local function satellites(roll, count, core, offset)
    -- Reserve the angular width of each disk, then divide the free space
    -- unevenly between them. Allow room for the center's full displacement.
    local nodes, free, total = {}, tau, 0
    for i = 1, count do
        local size = i == 1 and roll(19, 24) or roll(5, 14)
        local outer = 110-size
        local inner = core+offset+size+6
        local r = i == 1 and outer or roll(inner, outer)
        local half = math.asin((size+3)/r)
        local gap = roll(1, 9)
        nodes[i] = {r=r, size=size, half=half, gap=gap, symbol=roll(1, 4),
                    branch=roll(1, 3), bend=roll(35, 110)/100}
        free, total = free-2*half, total+gap
    end
    local angle = math.rad(roll(0, 359))
    for _, node in ipairs(nodes) do
        node.angle = angle + node.half
        angle = angle + 2*node.half + free*node.gap/total
    end
    for i, node in ipairs(nodes) do
        local next_node = nodes[i%count+1]
        local gap = (next_node.angle-node.angle)%tau
        if gap > 0.95 then
            -- Leave room for the four-pixel end ring and its glow before
            -- the next satellite, even when the two orbits nearly coincide.
            local clearance = math.asin((next_node.size+8)/next_node.r)
            node.sweep = math.min(gap*0.72, gap-clearance)
        end
    end
    return nodes
end

local function inscription(roll)
    -- Keep the inscription independent of the inner satellites.
    local bands, total = {}, 0
    for i = 1, roll(4, 6) do
        local gap = i == 1 and 5 or roll(1, 3)
        local length = roll(4, 13)
        bands[i] = {gap=gap, length=length, ornament=roll(1, 3), height=roll(10, 26)}
        total = total+gap+length
    end
    local angle, step = math.rad(roll(0, 359)), tau/total
    for _, band in ipairs(bands) do
        band.marker = angle + band.gap*step/2
        band.start = angle + band.gap*step
        band.sweep = band.length*step
        band.marks = math.floor(band.sweep*126/15)
        -- Fit the marker between the two ends of the inscription.
        local half = math.sin(band.gap*step/2)
        if band.gap >= 3 then
            local limit = math.floor(128*half)-2
            local size = band.gap == 5 and roll(17, 24) or roll(9, 15)
            band.seal = math.min(size, limit)
            band.symbol = roll(1, 4)
        else
            band.width = math.min(band.gap == 2 and 13 or 6, math.floor(138*half)-2)
        end
        angle = band.start + band.sweep
    end
    return bands
end

return function(seed)
    local stream, index = game.seed_word(seed, 400), 0
    local function roll(low, high)
        index = index+1
        return low + game.random_int(stream, index, high-low+1)
    end
    local core, offset = 27+game.random_int(seed, 9, 9), roll(10, 20)
    local count = 5+game.random_int(seed, 0, 5)
    local nodes = satellites(roll, count, core, offset)
    return {core=core, offset=offset, nodes=nodes, bands=inscription(roll)}
end

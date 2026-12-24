local art = require("landmarks")

-- Natural strata share a height field so their exposed edges follow one another.
local function surface(layers)
    for _, band in ipairs({{644,"g"}, {647,"V"}, {660,"v"}, {675,"B"}, {691,"#"}}) do
        layers[#layers+1] = {kind="landscape", scale=74, surface=band[1], amplitude=26,
                             ink=band[2], seed=10, height=720}
    end
    layers[#layers+1] = {kind="fill", y=720, ink="#"}
    -- Level the building sites beneath the pines.
    layers[#layers+1] = {kind="fill", x=72, width=496, y=600, height=50, material="air"}
    layers[#layers+1] = {kind="fill", x=72, width=496, y=650, height=4, ink="g"}
    layers[#layers+1] = {kind="fill", x=72, width=496, y=654, height=12, ink="V"}
    for _, x in ipairs({96, 480}) do
        layers[#layers+1] = {kind="building", x=x, width=96, surface=650, scale=96, floors=3}
    end
end

-- Lay down all the stone before carving. In the overlap, a tunnel from
-- either side opens the rock, even if the other biome has a different seed.
local function underground(layers)
    local ore, holes = {}, {}
    local function biome(x, width, y, height, colors, seed, size)
        local function vein(id, scale, threshold, ink)
            local out = id == 0 and layers or (ink and ore or holes)
            out[#out+1] = {kind="caves", x=x, width=width, y=y, height=height,
                scale=scale, threshold=threshold, seed=seed + id, fade=120,
                material=ink and "rock" or "air", ink=ink}
        end
        if colors[1] then vein(0, 45, 256, colors[1]) end
        vein(1, 35, 109, colors[2])
        vein(2, 10, 69, colors[3])
        vein(2, 10, 45, colors[4])
        vein(3, size, 150, colors[3])
        vein(3, size, 143, colors[2])
        vein(3, size, 132)
        vein(4, 17, 72)
    end
    local moss = {false, "d", "v", "g"}
    local west = -2147483648
    -- The two moss regions use the same field. Either one has full strength
    -- where they meet, and only the central strip needs both sets of samples.
    biome(west, 120-west, 662, 468, moss, 20, 48)
    biome(-120, nil, 662, 676, moss, 20, 48)
    biome(west, 108-west, 950, nil, {"N", "D", "M", "S"}, 30, 67)
    biome(-108, nil, 1158, nil, {"B", "r", "o", "G"}, 40, 58)

    -- A vein of slate where the reef meets the foundry. Both sets of caves
    -- run through it, carrying cold and warm flecks across the fault.
    layers[#layers+1] = {kind="caves", x=-124, width=248, y=1120, seed=62,
                         scale=39, threshold=154, fade=112, material="rock", ink="d"}
    layers[#layers+1] = {kind="caves", x=-112, width=224, y=1120, seed=63,
                         scale=12, threshold=92, fade=96, material="rock", ink="m"}
    for _, layer in ipairs(ore) do layers[#layers+1] = layer end
    layers[#layers+1] = {kind="caves", x=-192, width=384, y=1152, seed=64,
                         scale=58, threshold=68, fade=144}
    for _, layer in ipairs(holes) do layers[#layers+1] = layer end

    -- A larger cut of the same noise field encloses each seam in brittle
    -- sandstone. Mining the bottom lets grains spill into the cave below.
    local function sand(x, y, width, height, scale, threshold)
        layers[#layers+1] = {kind="caves", x=x, y=y, width=width, height=height,
            scale=scale, threshold=threshold+36, seed=82, fade=30, material="rock", ink="w"}
        layers[#layers+1] = {kind="caves", x=x, y=y, width=width, height=height,
            scale=scale, threshold=threshold, seed=82, fade=30, material="sand"}
    end
    sand(405, 669, 237, 86, 21, 110)
    sand(590, 1270, 395, 162, 32, 62)
    sand(1150, 1240, nil, 186, 26, 55)
    sand(100, 1640, nil, nil, 27, 47)
end

-- Choose sites once, leaving the shaft and both gallery exits clear. The
-- basin profile, rock lining and loose sediment are generated per chunk.
local function pools(layers, seed)
    local function basin(id, x, y, width, height, ink, sand, bank)
        local offset = game.random_int(seed, id, 25)
        if bank then
            -- Buttress the pool with a broad, irregular shelf of local stone.
            local function shelf(i, scale, threshold, color)
                layers[#layers+1] = {kind="caves", x=x-56, y=y-18, width=width+112,
                    height=height+66, ink=color, material=color and "rock" or "air",
                    scale=scale, threshold=threshold, fade=55, seed=id+100*i}
            end
            shelf(1, 35, 218, bank)
            shelf(2, 16, 97, ink)
            shelf(3, 8, 64, bank)
            shelf(4, 17, 84)
        end
        layers[#layers+1] = {kind="reservoir", x=x+offset, y=y, width=width-offset,
            height=height, ink=ink, sand=sand, seed=id}
    end
    basin(200, 6, 704, 202, 92, "v", 6, "d")
    basin(201, 216, 1260, 256, 108, "d", 12, "B")
    basin(202, -960, 1088, 168, 68, "M", 0, "D")
    basin(203, -582, 1540, 214, 82, "D", 2, "N")
    basin(204, 1120, 1720, 184, 68, "r", 7, "B")

    -- Outlying springs and glacial pools. Stagger the two sides of the valley.
    for i = 1, 5 do
        local span = 96 + game.random_int(seed, 300+i, 149)
        local drop = game.random_int(seed, 310+i, 175)
        local x = i%2 == 1 and 180-i*486 or 320+i*486
        basin(210+i, x, 628, span, 92, "v", 4)
        basin(220+i, 72-i*498, 1690+drop, 326-span, 102, "D", 0, "N")
    end
end

-- One grouped callback turns a dungeon crossing into the Mint's clockwork gate.
-- Its chains fasten to the first solid course above the hall, even when the
-- seeded chamber height changes.
local function clockwork(chunk, x, y, seed)
    local cx, cy = 336-x, 1008-y
    local function bar(left, top, width, height, ink)
        chunk:fill("rock", left, top, width, height)
        chunk:paint(ink:rep(width*height), left, top, width, height)
    end
    chunk:fill("air", cx-70, cy-57, 140, 114)
    for _, side in ipairs({-1, 1}) do
        local post = cx + side * 53
        local anchor = cy-57
        while anchor > 0 and chunk:material(post, anchor) == "air" do anchor = anchor - 1 end
        for i = anchor, cy+23, 5 do
            bar(post-1, i, 3, 4, "b")
            bar(post, i+2, 1, 4, "Y")
        end
        chunk:fill("air", post-1, cy-9, 3, 18)
        bar(post-3, cy-11, 7, 2, "G")
        bar(post-3, cy+9, 7, 2, "G")
        bar(post-8, cy+24, 17, 23, "B")
        bar(post-7, cy+25, 15, 12, "G")
        bar(post-5, cy+27, 11, 8, "Y")
        bar(post-2, cy+29, 5, 4, "C")
    end
    -- The crown surrounds the traveller, leaving four routes in and out.
    for i = 0, 14 do
        local radius = 26 + math.floor(math.sqrt(196-i*i))
        for _, side in ipairs({-1,1}) do
            bar(cx+side*radius-1, cy-10-i, 3, 1, "G")
            bar(cx+side*radius-1, cy+10+i, 3, 1, "G")
        end
    end
    for i = 0, 13 do
        local dx = 11+i
        bar(cx-dx, cy+34+i, dx*2, 1, i%4 == 0 and "Y" or "b")
    end
    for i = 0, 7 do
        local x1 = cx + (i%2 == 0 and 1 or -1) * (16 + math.floor(i/2)*6)
        local drop = game.random_int(seed, i, 16) + 4
        bar(x1, cy-56, 2, drop, "G")
        bar(x1-1, cy-56+drop, 4, 4, "Y")
    end
end

return function(seed, gates)
    local layers = {}
    surface(layers)
    underground(layers)
    pools(layers, seed)
    layers[#layers+1] = {kind="fill", x=246, width=148, y=650, height=130, material="air"}

    local function image(source, x, y, material)
        layers[#layers+1] = {kind="image", source=source, x=x, y=y, material=material}
    end
    for i, x in ipairs({77, 103, 194, 219, 423, 464, 554}) do
        local height = 58 + game.random_int(seed, 100+i, 58)
        image(art.pine(game.seed_word(seed, i), height), x-23, 653-height, "wood")
    end
    image(art.bridge(), 224, 620, "wood")
    -- The Mint's lowest gallery breaks out into two natural passages.
    -- Place them before the masonry so the mouths meet its doors cleanly.
    art.passage(layers, {
        {-192,1200,10}, {-253,1193,23}, {-329,1238,15}, {-368,1306,27},
        {-439,1299,17}, {-522,1327,32}, {-608,1341,20}, {-608,1370,15},
    })
    art.passage(layers, {
        {960,1200,10}, {1004,1207,23}, {1088,1268,15}, {1098,1320,29},
        {1043,1390,16}, {1056,1440,21}, {1056,1570,12},
    })
    layers[#layers+1] = {kind="dungeon", x=-192, width=1152, y=864, height=384,
                         seed=50, scale=96, passage=18}
    local banner = art.banner()
    for x = -96, 864, 96 do
        for y = 912, 1200, 96 do image(banner, x-5, y-24, "wood") end
    end
    layers[#layers+1] = {kind="fill", x=324, width=24, y=755, height=258, material="air"}
    layers[#layers+1] = {kind="lua", x=192, width=256, y=896, height=192, generate=clockwork}

    -- The ice shelf holds water above the caves. A breach releases the lake.
    layers[#layers+1] = {kind="fill", x=-768, width=320, y=1353, height=115, material="air"}
    layers[#layers+1] = {kind="image", source=art.reef(seed), x=-768, y=1353, palette={C="water"}}
    layers[#layers+1] = {kind="building", x=768, y=1440, width=576, surface=1610,
                         scale=96, seed=55, floors=4, material="rock"}
    image(art.forge(), 768, 1590)
    for i = 3, 4 do
        local gate = gates[i]
        layers[#layers+1] = {kind="fill", x=gate[1]-32, y=gate[2]-25, width=64,
                             height=36, material="air"}
    end
    require("props")(layers)
    game.map_generator(layers, {{x=192, y=896, columns=4, rows=3}})
end

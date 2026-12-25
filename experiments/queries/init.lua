world.define_materials {
  prop="wood",
  materials={
    {name="rock", type="solid", color=0x495573},
    {name="wood", type="solid", color=0xbb663e, float=true},
    {name="sand", type="powder", color=0xffbb4d},
    {name="water", type="liquid", color=0x118adc, alpha=175, quench=true},
  },
}

game.name = "Lua queries"

local function measure(label, iterations, run)
    for i = 1, 200 do run() end
    collectgarbage()
    local start = os.clock()
    for i = 1, iterations do run() end
    local ns = (os.clock() - start) * 1e9 / iterations
    print(string.format("%-24s %8.0f ns/op", label, ns))
end

-- Read one Survey core and count a Reservoirs tank in a fixed snapshot.
local function column()
    return world.cells(156, 384, 8, 256)
end

local function tank_cells()
    return world.cells(128, 448, 64, 128)
end

local function water()
    return world.count_material("water", 128, 448, 64, 128)
end

local function pieces()
    return world.props()
end

local function tanks()
    return world.props{group=1}
end

local function controls(label, sample)
    measure(label, 300000, function() world.input[0] = sample end)
    local actual = world.input[0]
    assert(actual.op == (sample.op or "idle"))
    for field, value in pairs(sample) do assert(actual[field] == value) end
end

function game.on_world()
    world.map_generator {{kind="fill", material="water", x=128, y=448, width=64, height=128}}
    local block = asset.prop{width=4, height=4}
    local tank = asset.prop{width=4, height=4, damage_group=1}

    function game.on_start()
        for i = 1, 24 do world.spawn(i <= 3 and tank or block, i * 16, 300) end
    end

    function game.on_tick(tick)
        if tick ~= "2" then return end
        local air = string.char(world.material_byte("air")):rep(8 * 64)
        local wet = string.char(world.material_byte("water"))
        assert(column() == air .. wet:rep(8 * 128) .. air)
        assert(tank_cells() == wet:rep(64 * 128) and water() == 64 * 128)
        local selected = tanks()
        assert(#pieces() == 24 and #selected == 3)
        for _, piece in ipairs(selected) do assert(piece.damage_group == 1) end
        measure("8 x 256 core", 50000, column)
        measure("64 x 128 tank", 50000, tank_cells)
        measure("64 x 128 water count", 50000, water)
        measure("all 24 pieces", 5000, pieces)
        measure("3 tanks by group", 5000, tanks)
        controls("idle", {})
        controls("movement", {left=true})
        controls("fill", {op="fill", material="water", x=3, y=4, radius=6, tap=true, up=true})
    end
end

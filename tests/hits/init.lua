dofile("../materials.lua")
game.name = "Damage tests"
local sources, handlers = world.damage_sources, world.damage_handlers

function game.on_role(role)
    if role == "client" then
        assert(not pcall(function() sources.props = "impact" end))
        assert(not pcall(function() handlers.players = error end))
        assert(not pcall(function() return sources.props end))
        assert(not pcall(function() return handlers[0] end))
    end
end

local function append(value)
    game.state = game.state .. value
end

function game.on_world(seed)
    assert(not pcall(world.damage, 0, {kind="cold"}))
    assert(not pcall(function() handlers.players = "carve" end))
    assert(not pcall(function() sources[0] = "blast" end))
    assert(not pcall(function() sources.props = "fall" end))
    assert(not pcall(function() sources[{group=256}] = "kick" end))
    assert(not pcall(function() sources["0"] = "impact" end))
    assert(not pcall(asset.prop, {width=4, height=4, damage_group=256}))

    assert(sources.players == nil and handlers.props == nil)
    assert(not pcall(function() world.damage_handlers = {} end))
    assert(not pcall(function() return sources[5] end))
    assert(not pcall(function() return handlers[{group=0}] end))
    assert(not pcall(function() sources.players = {"burn", [3]="arrow"} end))
    assert(not pcall(function() sources.players = {"burn", extra=true} end))
    assert(not pcall(function() handlers.props = setmetatable({}, {}) end))
    assert(not pcall(function() handlers.props = {[2]=error} end))
    assert(not pcall(function() sources.players = "burn\0x" end))
    local list = {"kick", "kick", "impact"}
    sources[0] = list
    list[1] = "burn"
    local copy = sources[0]
    assert(#copy == 2 and copy[1] == "kick" and copy[2] == "impact")
    copy[1] = "arrow"
    assert(sources[0][1] == "kick")
    sources[0] = nil
    assert(sources[0] == nil)

    -- No lifecycle callbacks. A disabled slot overrides the global selection.
    if seed ~= "1" then
        sources.players = "burn"
        sources[1] = {}
        assert(#sources[1] == 0 and sources.players[1] == "burn")
        if seed ~= "2" then sources[1] = nil end
        handlers.players = function(e)
            assert(e.kind == "burn" and not e.manual)
            assert(e.x == 53 + 30 * e.slot and e.y == 65)
            assert((net.topic.hits or "") == game.state)
            assert(#game.state == (tonumber(e.tick) - 1) * 2 + e.slot)
            assert(not pcall(function() return world.player[0] end))
            assert(not pcall(function() sources[0] = "fall" end))
            assert(not pcall(function() return handlers.players end))
            assert(not pcall(world.damage, 1, {kind="fire"}))
            assert(not pcall(world.particle, "rock", 1, 2, 0, 0))
            assert(not pcall(world.particle, "oil", 1, 2, -129, 0))
            assert(not pcall(world.particle, "oil", 1, 2, 0, 128))
            assert(not world.particle("sand", -1, 2, 0, 0))
            assert(world.particle("blood", e.x, e.y, 127, -128))
            append("B")
            net.topic.hits = game.state
            if seed == "3" and e.slot == 1 then return "invalid" end
        end
        return
    end

    local box = asset.prop {width=6, height=6, damage_group=7}
    local group = {group=7}
    local id, saved
    handlers.players = function(e)
        assert(e.target == "player" and e.slot == 0 and e.source_instance == id)
        assert(e.kind == ("cold"):rep(64) and e.manual and e.amount == 2.5)
        net.topic.health = 10 - e.amount
        append("P")
    end
    handlers[0] = function() append("S") return true end
    local chain = {function(e)
        assert(e.piece and e.target == "prop" and e.group == 7 and e.instance == id)
        append("A")
    end, "carve", function() append("C") end}
    handlers.props = chain
    local saved_chain = handlers.props
    assert(saved_chain[1] == chain[1] and saved_chain[2] == "carve" and #saved_chain == 3)
    chain[1], saved_chain[1] = error, error
    handlers[group] = function(e)
        append("G")
        if e.kind == "shield" then return false end
    end
    function game.on_tick(tick)
        if tick == "1" then
            world.place_player(0, 50, 60)
            id = world.spawn(box, 60, 65)
            handlers[id] = function(e)
                assert(e.source_slot == 0 and e.amount == 1)
                append("I")
            end
            -- Grow and compact the instance list around a live callback.
            for i = 200, 101, -1 do
                sources[tostring(i)] = "impact"
                handlers[tostring(i)] = error
            end
            for i = 101, 200 do
                handlers[tostring(i)] = nil
                sources[tostring(i)] = nil
            end
            local instance_handler = handlers[id]
            assert(type(instance_handler) == "function")
            assert(not pcall(function() handlers[id] = {"carve", "invalid"} end))
            assert(handlers[id] == instance_handler)
            world.damage(id, {kind="shield", source=0})
            world.damage(id, {kind="pick", x=60, y=65, source=0})
            world.damage("999", {kind="missing"})
            world.damage(4, {kind="absent"})
            world.damage(id, {kind="outside", x=2147483647, y=-2147483648})
            assert(not pcall(world.damage, "0", {kind="x"}))
            assert(not pcall(world.damage, id, {kind="x", source="0"}))
            assert(not pcall(world.damage, id, {kind="x", source=5}))
            assert(not pcall(world.damage, id, {kind="x", amount=-1}))
            assert(not pcall(world.damage, id, {kind="x", x=2}))
            assert(not pcall(world.damage, id, {kind="", amount=0}))
            assert(not pcall(world.damage, id, {kind="cold\0", amount=0}))
            assert(not pcall(world.damage, 0, {kind="x", amount=0/0}))
            assert(not pcall(world.damage, 0, {kind="x", extra=true}))
            assert(not pcall(world.particle, "blood", 1, 2, 0, 0))
        elseif tick == "2" then
            local p = world.props()[1]
            assert(p.pixels == 35 and p.damage_group == 7)
            saved = p.ref
            assert(game.state == "IGIGAC")
            handlers[id] = nil
            handlers[group] = {"carve", function() append("X") return false end}
            world.damage(p.ref, {kind="chip"})
            world.damage(0, {kind=("cold"):rep(64), amount=2.5, source=id})
            -- Handler selection by itself must leave this physical kick silent.
            world.input[0] = {op="kick"}
        elseif tick == "3" then
            assert(not pcall(world.damage, saved, {kind="stale"}))
            assert(game.state == "IGIGACXSP" and net.topic.health == 7.5)
            assert(world.props()[1].pixels == 34)
            handlers[group] = {}
            assert(handlers[{group=7}] == nil)
            sources.props = "kick"
            sources[group] = {}
            sources[id] = "kick"
            assert(not pcall(function() sources[id] = {"impact", "invalid"} end))
            assert(not pcall(function() handlers[id] = "invalid" end))
            world.input[0] = {op="kick"}
        elseif tick == "4" then
            assert(world.props()[1].pixels == 33)
            sources[id] = nil
            sources[group] = nil
            assert(sources[group] == nil and sources[id] == nil)
            handlers.props = "carve"
            assert(handlers.props == "carve")
            world.damage(id, {kind="native"})
        elseif tick == "5" then
            assert(world.props()[1].pixels == 32)
            handlers.props = nil
            world.damage(id, {kind="unhandled"})
        end
    end
end

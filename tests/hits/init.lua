game.name = "Damage tests"

function game.on_role(role)
    if role == "client" then
        assert(not pcall(game.damage_sources, "props", "impact"))
        assert(not pcall(game.damage_handlers, "players", error))
    end
end

local function append(value)
    game.state = game.state .. value
end

function game.on_world(seed)
    assert(not pcall(game.damage, 0, {kind="cold"}))
    assert(not pcall(game.damage_handlers, "players", "carve"))
    assert(not pcall(game.damage_sources, 0, "blast"))
    assert(not pcall(game.damage_sources, "props", "fall"))
    assert(not pcall(game.damage_sources, {group=256}, "kick"))
    assert(not pcall(game.damage_sources, "0", "impact"))
    assert(not pcall(game.prop, {width=4, height=4, damage_group=256}))

    -- No lifecycle callbacks. A disabled slot overrides the global selection.
    if seed ~= "1" then
        game.damage_sources("players", "burn")
        game.damage_sources(1)
        if seed ~= "2" then game.damage_sources(1, nil) end
        game.damage_handlers("players", function(e)
            assert(e.kind == "burn" and not e.manual)
            assert(e.x == 53 + 30 * e.slot and e.y == 65)
            assert((game.topic.hits or "") == game.state)
            assert(#game.state == (tonumber(e.tick) - 1) * 2 + e.slot)
            assert(not pcall(function() return game.player[0] end))
            assert(not pcall(game.damage_sources, 0, "fall"))
            assert(not pcall(game.damage, 1, {kind="fire"}))
            assert(not pcall(game.particle, "rock", 1, 2, 0, 0))
            assert(not pcall(game.particle, "oil", 1, 2, -129, 0))
            assert(not pcall(game.particle, "oil", 1, 2, 0, 128))
            assert(not game.particle("sand", -1, 2, 0, 0))
            assert(game.particle("blood", e.x, e.y, 127, -128))
            append("B")
            game.topic.hits = game.state
            if seed == "3" and e.slot == 1 then return "invalid" end
        end)
        return
    end

    local box = game.prop {width=6, height=6, damage_group=7}
    local group = {group=7}
    local id, saved
    game.damage_handlers("players", function(e)
        assert(e.target == "player" and e.slot == 0 and e.source_instance == id)
        assert(e.kind == ("cold"):rep(64) and e.manual and e.amount == 2.5)
        game.topic.health = 10 - e.amount
        append("P")
    end)
    game.damage_handlers(0, function() append("S") return true end)
    game.damage_handlers("props", function(e)
        assert(e.piece and e.target == "prop" and e.group == 7 and e.instance == id)
        append("A")
    end, "carve", function() append("C") end)
    game.damage_handlers(group, function(e)
        append("G")
        if e.kind == "shield" then return false end
    end)
    function game.on_tick(tick)
        if tick == "1" then
            game.place_player(0, 50, 60)
            id = game.spawn(box, 60, 65)
            game.damage_handlers(id, function(e)
                assert(e.source_slot == 0 and e.amount == 1)
                append("I")
            end)
            -- Grow and compact the instance list around a live callback.
            for i = 200, 101, -1 do
                game.damage_sources(tostring(i), "impact")
                game.damage_handlers(tostring(i), error)
            end
            for i = 101, 200 do
                game.damage_handlers(tostring(i))
                game.damage_sources(tostring(i), nil)
            end
            assert(not pcall(game.damage_handlers, id, "carve", "invalid"))
            game.damage(id, {kind="shield", source=0})
            game.damage(id, {kind="pick", x=60, y=65, source=0})
            game.damage("999", {kind="missing"})
            game.damage(4, {kind="absent"})
            assert(not pcall(game.damage, id, {kind="x", x=2}))
            assert(not pcall(game.damage, id, {kind="", amount=0}))
            assert(not pcall(game.damage, id, {kind="cold\0", amount=0}))
            assert(not pcall(game.damage, 0, {kind="x", amount=0/0}))
            assert(not pcall(game.damage, 0, {kind="x", extra=true}))
            assert(not pcall(game.particle, "blood", 1, 2, 0, 0))
        elseif tick == "2" then
            local p = game.props()[1]
            assert(p.pixels == 35 and p.damage_group == 7)
            saved = p.ref
            assert(game.state == "IGIGAC")
            game.damage_handlers(id, nil)
            game.damage_handlers(group, "carve", function() append("X") return false end)
            game.damage(p.ref, {kind="chip"})
            game.damage(0, {kind=("cold"):rep(64), amount=2.5, source=id})
            -- Handler selection by itself must leave this physical kick silent.
            game.input[0] = {op="kick"}
        elseif tick == "3" then
            assert(not pcall(game.damage, saved, {kind="stale"}))
            assert(game.state == "IGIGACXSP" and game.topic.health == 7.5)
            assert(game.props()[1].pixels == 34)
            game.damage_handlers(group)
            game.damage_sources("props", "kick")
            game.damage_sources(group)
            game.damage_sources(id, "kick")
            assert(not pcall(game.damage_sources, id, "impact", "invalid"))
            assert(not pcall(game.damage_handlers, id, "invalid"))
            game.input[0] = {op="kick"}
        elseif tick == "4" then
            assert(game.props()[1].pixels == 33)
            game.damage_sources(id, nil)
            game.damage_sources(group, nil)
            game.damage_handlers("props", "carve")
            game.damage(id, {kind="native"})
        elseif tick == "5" then
            assert(game.props()[1].pixels == 32)
            game.damage_handlers("props")
            game.damage(id, {kind="unhandled"})
        end
    end
end

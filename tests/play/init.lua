game.name = "Gameplay tests"

local lobby, player, input = game.lobby, game.player, game.input
assert(not pcall(function() return player[0] end))
assert(not pcall(function() return input[0] end))
assert(not pcall(function() input[0] = {} end))
assert(not pcall(function() game.player = {} end))
assert(not pcall(function() game.input = {} end))
assert(lobby.capacity == 5 and lobby.hz == 60 and lobby.chunk_size == 64)
assert(not pcall(function() lobby.hz = 30 end))
assert(not pcall(function() return lobby.count end))
assert(not pcall(function() game.state = "early" end))

local events = {}
local function event(value)
    events[#events + 1] = value
end

function history()
    return table.concat(events, ",")
end

function game.on_player_join(slot)
    assert(game.player[slot].slot == slot)
    event("+" .. slot)
end

function game.on_player_leave(slot)
    assert(player[slot] == nil and input[slot] == nil)
    assert(not pcall(function() game.input[slot] = {} end))
    assert(not pcall(game.place_player, slot, 10, 20))
    assert(not pcall(game.remove_player, slot))
    event("-" .. slot)
end

function game.on_stop()
    assert(not pcall(function() return game.lobby.tick end))
    assert(not pcall(function() return game.state end))
    assert(not pcall(game.after, 1, error))
    assert(not pcall(game.work_slice, {0}, 1))
    event("stop")
end

local ready = {63, 23, 0, 23}

local function check_work()
    local slice = game.work_slice
    assert(#slice({}, 64) == 0 and #slice(ready, 0) == 0)
    assert(table.concat(slice(ready, 2), ",") == "0,23")
    assert(table.concat(slice(ready, 64), ",") == "0,23,63")
    assert(table.concat(ready, ",") == "63,23,0,23")
    local all = {}
    for id = 0, 63 do all[id + 1] = id end
    assert(#slice(all, 64) == 64)
    assert(slice(all, 1, "18446744073709551615")[1] == 63)
    for _, invalid in ipairs({{64}, {-1}, {1.5}, {"1"}, {[2]=1}, {0, extra=1}}) do
        assert(not pcall(slice, invalid, 1))
    end
    assert(not pcall(slice, false, 1))
    assert(#slice(all, 2^53-1) == 64)
    assert(not pcall(slice, ready, -1) and not pcall(slice, ready, 2^53))
    assert(not pcall(slice, ready, 1.5) and not pcall(slice, ready, 1, -1))
    assert(not pcall(slice, ready, 1, "18446744073709551616"))
end

function game.on_role(role)
    assert(lobby.role == role)
    if role == "client" then
        assert(game.presentation == nil)
        assert(not pcall(function() game.presentation = {flash_hold=1} end))
        assert(not pcall(game.image, "J", 1, 1))
        assert(not pcall(game.prop, {width=1,height=1}))
        assert(not pcall(game.map_generator, "terrain"))
        assert(not game.texture_request(0xf000) and not game.texture_request(0xf07f))
        assert(game.texture_request(0xefff) and game.texture_request(0xf080))
        assert(not pcall(game.texture_request, 0) and not pcall(game.texture_request, 65536))
        assert(game.world_layout == nil)
        assert(not pcall(function() game.world_layout = {initial={0,0,1,1}} end))
        function game.on_start()
            assert(not pcall(function() game.on_view = nil end))
            assert(game.lobby.slot == 2 and game.lobby.tick == "77")
            event("start")
        end
        function game.on_view(tick)
            assert(not pcall(function() return game.state end))
            assert(not pcall(function() game.state = "client" end))
            assert(lobby.role == "client" and not lobby.seed and lobby.tick == tick)
            assert(lobby.count == #game.players() and not game.player[0].x)
            assert(game.player[2].x == -63.5)
            if tick == "80" then
                assert(player[2].input.x == -54 and input[2].x == -54)
            else
                assert(input[2] == nil)
            end
            assert(not pcall(function() game.input[0] = {} end))
            assert(not pcall(game.place_player, 2, 10, 20))
            assert(not pcall(game.remove_player, 2))
            assert(not pcall(game.add_active_zone, 0, 0, 1, 1))
            assert(not pcall(game.remove_active_zone, 1))
            assert(not pcall(game.player_fits, 10, 20))
            assert(not pcall(game.spawn_material, "rock", 0, 0))
            assert(not pcall(game.after, 1, function() end))
            assert(not pcall(game.work_slice, ready, 1))
            assert(not game.chunk(0, 0) and not game.cell(-65, 0))
            assert(not game.cell(-2147483648, 2147483647))
            assert(game.chunk_request(-1, 0))
            assert(not game.chunk_request(0, 0) and not game.chunk_request(-65, 0))
            assert(not game.chunk_request(2147483647, -2147483648))
            local list = game.chunks()
            assert(#list == 1 and list[1].x == -64 and list[1].y == 0)
            local bytes, x, y = game.chunk(-1, 0)
            assert(#bytes == 4096 and x == -64 and y == 0)
            assert(game.cell(-1, 0) == "water" and game.material_name(bytes:byte(64)) == "water")
            local props = game.props()
            assert(#props == 1 and props[1].x == -64 and props[1].mask:byte(2) == 5)
            assert(not props[1].ref and not props[1].instance)
            game.input[2] = {op="kick", left=true}
            assert(input[2] == nil or input[2].op == "idle")
            event(tick)
        end
        return
    end

    local block = game.prop {width=6, height=6}
    local id = game.bind_placement(64, block)
    local instance, old, saved
    function game.on_start()
        assert(not pcall(function() game.on_tick = error end))
        check_work()
        assert(lobby.role == "host" and lobby.slot == 0 and lobby.tick == "0")
        assert(lobby.seed == "57017" and lobby.hz == 60 and lobby.capacity == 5)
        assert(not pcall(game.after, 0, error) and not pcall(game.every, 1.5, error))
        assert(game.cancel(game.after(2^53-1, error)))
        assert(game.cancel(game.every(2^32, error)))
        assert(not pcall(game.after, 2^53, error) and not pcall(game.every, "1", error))
        assert(not pcall(game.after, 1, 0) and not pcall(game.cancel, -1))
        for _, slot in ipairs{-1, 5, 1.5, "0", false} do
            assert(not pcall(function() return player[slot] end))
            assert(not pcall(function() return input[slot] end))
            assert(not pcall(function() input[slot] = {} end))
        end
        assert(not pcall(function() player[0] = {} end))
        assert(not pcall(function() input[0] = nil end))
        assert(not pcall(function() input[0] = {left=1} end))
        assert(not pcall(function() input[0] = {tap="true"} end))
        assert(not pcall(function() game.input[0] = {left=true, right=true} end))
        assert(not pcall(function() game.input[0] = {op="place", prop=95} end))
        assert(not pcall(function() game.input[0] = {op="despawn"} end))
        assert(not pcall(function() game.input[0] = {unknown=true} end))
        assert(not pcall(function() game.input[4] = {} end))
        assert(not pcall(game.place_player, 4, 10, 20))
        assert(not pcall(game.remove_player, 4))
        assert(not pcall(game.place_player, 0, 1.5, 0))
        assert(not pcall(game.place_player, 0, 2147483643, 0))
        assert(not pcall(game.player_fits, 0, 2147483639))
        assert(game.player_fits(200, 400))
        assert(not pcall(game.spawn_material, "fog", 1, 1))
        assert(not pcall(game.spawn_material, "wood", 1, 1, 2^31))
        assert(not pcall(game.spawn_material, "air", 2147483648, 0))
        local released = game.prop {width=1, height=1}
        released:release()
        assert(not pcall(game.spawn, released, 0, 0))
        assert(not pcall(game.spawn, block, 0, 0, "missing"))
        assert(not pcall(game.destroy, "0"))
        assert(not pcall(game.destroy, "18446744073709551616"))
        assert(not pcall(game.send_map, "no-generator", ""))
        assert(game.material_name(9) == "smoke" and game.material_name(38) == "smoke")
        assert(game.material_name(39) == "fire" and game.material_name(98) == "fire")
        assert(not pcall(game.material_name, 99))
        assert(not pcall(game.apply_force, "1", 0/0, 1))
        assert(not pcall(game.apply_force, "1", math.huge, 1))
        assert(not pcall(game.apply_force, "1", 1, -2^128))
        assert(not game.cell(-1, -1) and not game.chunk(2147483647,-2147483648))
        assert(#game.chunks() > 0)
        saved = game.chunk(100, 400)
        assert(game.cell(100, 400) == "air")
        game.spawn_material("rock", 100, 400, 2)
        game.spawn_material("air", 99, 400)
        game.spawn_material("wood", 100, 400)
        game.spawn_material("wood", -1, 400, 1)
        game.spawn_material("rock", -2147483648, 2147483647, 16)
        assert(game.cell(100, 400) == "air")
        instance = game.spawn(block, 200, 400)
        game.spawn_material("rock", 200, 400)
        game.apply_force(instance, 10, 0)
        game.place_player(0, 317, 571)
        input[0] = {left=true}
        local first = input[0]
        game.input[0] = {op="toggle_flight", right=true}
        assert(first.left and input[0].right and not input[0].left)
        input[0].right = false
        assert(not pcall(function() input[0] = {radius=0} end))
        assert(player[0].input.right and input[0].op == "toggle_flight")
        event("start")

        local cancelled
        game.after(1, function(id, tick)
            assert(tick == "1" and not game.cancel(id))
            assert(game.cancel(cancelled) and not game.cancel(cancelled))
            for i=1,100 do game.after(2, function() end) end
            event("one")
        end)
        cancelled = game.after(1, error)
        game.every(2, function(id, tick)
            event("repeat" .. tick)
            if tick == "4" then
                assert(game.cancel(id) and not game.cancel(id))
            end
        end)
        game.after(2, function() event("two") end)
        game.after(5, function()
            game.spawn_material("wood", 120, 410)
            event("five")
        end)
    end

    function game.on_tick(tick)
        local expected = {"0,23", "0,63", "23,63"}
        local jobs = game.work_slice(ready, 2)
        assert(table.concat(jobs, ",") == expected[tonumber(tick) % 3 + 1])
        assert(table.concat(game.work_slice(ready, 2, tick), ",") == table.concat(jobs, ","))
        local p = game.player[0]
        assert(lobby.tick == tick and #game.players() == lobby.count)
        assert(not pcall(function() lobby.count = 4 end))
        assert(lobby["tick\0extra"] == nil)
        if tick == "1" then
            assert(not p.x and p.input.right and p.input.op == "toggle_flight")
        elseif tick == "2" then
            assert(game.cell(100, 400) == "rock" and game.cell(99, 400) == "air")
            assert(game.cell(0, 400) == "wood" and game.cell(1, 400) == "air")
            assert(game.cell(200, 400) == "air")
            assert(game.chunk(100, 400) ~= saved)
            assert(p.flying and p.x and p.damage == nil)
            assert(not game.player[1].x and game.player[1].input)
            game.place_player(1, 400, 450)
            game.input[1] = {op="toggle_flight", left=true}
            assert(game.player_fits(100, 400) == false)
            assert(game.player_fits(200, 400) == false)
            assert(game.player_fits(220, 400))
            local piece = game.props()[1]
            assert(piece.instance == instance and piece.vx > 0)
            old = piece.ref
            game.apply_force(piece.ref, 0, -5)
            game.input[0] = {op="place", prop=id, x=260, y=410}
        elseif tick == "3" then
            assert(game.player[1].flying and game.player[1].facing_left)
            game.remove_player(1)
            game.place_player(1, 420, 450)
            assert(not pcall(game.apply_force, old, 1, 1))
            local pieces = game.props()
            assert(#pieces == 2 and not pieces[2].instance)
            game.apply_force(pieces[2].ref, 10, 0)
            game.input[0] = {op="fill", material="water", x=170, y=430, radius=3}
        elseif tick == "4" then
            local fresh = game.player[1]
            assert(fresh.x == 420 and not fresh.flying and not fresh.facing_left)
            assert(game.props()[2].vx > 0)
            assert(game.cell(170, 430) == "water" and game.player_fits(170, 430))
            game.place_player(0, 400, 500)
            game.place_player(0, 350, 470)
            assert(game.player[0].x == p.x)
        elseif tick == "5" then
            assert(p.x == 350 and p.y == 470 and p.flying and p.vx == 0 and p.vy == 0)
            game.place_player(0, 400, 500)
            game.remove_player(0)
            game.input[0] = {right=true}
        elseif tick == "6" then
            assert(not p.x and game.lobby.count == 2)
            game.remove_player(0)
            game.place_player(0, 310, 475)
            assert(game.cell(120, 410) == "wood")
            assert(game.player[1].input.op == "kick" and not game.player[1].x)
        end
        event(tick)
        game.state = history()
    end
end

game.name = "Gameplay tests"

local lobby, player, input = net.lobby, world.player, world.input
assert(not pcall(function() return player[0] end))
assert(not pcall(function() return input[0] end))
assert(not pcall(function() input[0] = {} end))
assert(not pcall(function() world.player = {} end))
assert(not pcall(function() world.input = {} end))
assert(lobby.capacity == 5 and lobby.hz == 60 and lobby.chunk_size == 64)
assert(not pcall(function() lobby.hz = 30 end))
assert(not pcall(function() return lobby.count end))
assert(not pcall(function() game.state = "early" end))
assert(not pcall(world.cells, 0, 0, 1, 1))
assert(not pcall(world.count_material, "air", 0, 0, 1, 1))
for byte = 0, 8 do assert(world.material_byte(world.material_name(byte)) == byte) end
assert(world.material_byte("smoke") == 38 and world.material_byte("fire") == 98)
assert(not pcall(world.material_byte, "water\0") and not pcall(world.material_byte, "fog"))

local events = {}
local function event(value)
    events[#events + 1] = value
end

function history()
    return table.concat(events, ",")
end

function game.on_player_join(slot)
    assert(world.player[slot].slot == slot)
    event("+" .. slot)
end

function game.on_player_leave(slot)
    assert(player[slot] == nil and input[slot] == nil)
    assert(not pcall(function() world.input[slot] = {} end))
    assert(not pcall(world.place_player, slot, 10, 20))
    assert(not pcall(world.remove_player, slot))
    event("-" .. slot)
end

function game.on_stop()
    assert(not pcall(function() return net.lobby.tick end))
    assert(not pcall(function() return game.state end))
    assert(not pcall(timer.after, 1, error))
    assert(not pcall(timer.work_slice, {0}, 1))
    event("stop")
end

local ready = {63, 23, 0, 23}

local function check_work()
    local slice = timer.work_slice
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

-- Compare an unaligned rectangle spanning six tiles with individual reads.
local function check_rectangle()
    local x, y, w, h = -5, 71, 81, 89
    local bytes, counts = world.cells(x, y, w, h), {}
    assert(#bytes == w * h)
    for dy = 0, h - 1 do
        for dx = 0, w - 1 do
            local name, byte = world.cell(x + dx, y + dy)
            assert(bytes:byte(1 + dy * w + dx) == byte)
            counts[name] = (counts[name] or 0) + 1
        end
    end
    for name, count in pairs(counts) do
        assert(world.count_material(name, x, y, w, h) == count)
    end
end

function game.on_role(role)
    assert(lobby.role == role)
    if role == "client" then
        assert(asset.presentation == nil)
        assert(not pcall(function() asset.presentation = {flash_hold=1} end))
        assert(not pcall(asset.image, "J", 1, 1))
        assert(not pcall(asset.prop, {width=1,height=1}))
        assert(not pcall(world.map_generator, {}))
        assert(not texture.request(0xf000) and not texture.request(0xf07f))
        assert(texture.request(0xefff) and texture.request(0xf080))
        assert(not pcall(texture.request, 0) and not pcall(texture.request, 65536))
        assert(world.layout == nil)
        assert(not pcall(function() world.layout = {initial={0,0,1,1}} end))
        function game.on_start()
            assert(not pcall(function() game.on_view = nil end))
            assert(net.lobby.slot == 2 and net.lobby.tick == "77")
            event("start")
        end
        function game.on_view(tick)
            assert(not pcall(function() return game.state end))
            assert(not pcall(function() game.state = "client" end))
            assert(lobby.role == "client" and not lobby.seed and lobby.tick == tick)
            assert(lobby.count == #world.players() and not world.player[0].x)
            assert(world.player[2].x == -63.5)
            if tick == "80" then
                assert(player[2].input.x == -54 and input[2].x == -54)
            else
                assert(input[2] == nil)
            end
            assert(not pcall(function() world.input[0] = {} end))
            assert(not pcall(world.place_player, 2, 10, 20))
            assert(not pcall(world.remove_player, 2))
            assert(not pcall(world.add_active_zone, 0, 0, 1, 1))
            assert(not pcall(world.remove_active_zone, 1))
            assert(not pcall(world.player_fits, 10, 20))
            assert(not pcall(world.spawn_material, "rock", 0, 0))
            assert(not pcall(timer.after, 1, function() end))
            assert(not pcall(timer.work_slice, ready, 1))
            assert(not world.chunk(0, 0) and not world.cell(-65, 0))
            assert(not world.cell(-2147483648, 2147483647))
            assert(world.chunk_request(-1, 0))
            assert(not world.chunk_request(0, 0) and not world.chunk_request(-65, 0))
            assert(not world.chunk_request(2147483647, -2147483648))
            local list = world.chunks()
            assert(#list == (tick == "80" and 8 or 1) and list[1].x == -64 and list[1].y == 0)
            local bytes, x, y = world.chunk(-1, 0)
            assert(#bytes == 4096 and x == -64 and y == 0)
            assert(world.cell(-1, 0) == "water" and world.material_name(bytes:byte(64)) == "water")
            assert(world.cells(-64, 0, 64, 64) == bytes)
            assert(world.cells(-2, 0, 2, 2) == string.char(0, 4, 0, 0))
            assert(world.count_material("water", -2, 0, 2, 2) == 1)
            assert(world.count_material("smoke", -64, 0, 64, 64) == 2)
            assert(world.count_material("fire", -64, 0, 5, 1) == 2)
            -- The next tile is loading and the preceding tile is only cached.
            assert(world.cells(-1, 0, 2, 1) == nil)
            assert(world.cells(-1, 0, 2^31-1, 1) == nil)
            assert(world.count_material("air", -65, 0, 2, 1) == nil)
            local props = world.props()
            assert(props[1].x == -64 and props[1].mask:byte(2) == 5)
            assert(not props[1].ref and not props[1].instance)
            if tick == "80" then
                check_rectangle()
                assert(#props == 2 and props[2].x == 64 and props[2].y == 128)
                assert(props[2].mask == string.rep("\0", 4095) .. string.char(2))
            else
                assert(#props == 1)
            end
            assert(not pcall(world.props, {group=1}))
            world.input[2] = {op="kick", left=true}
            assert(input[2] == nil or input[2].op == "idle")
            event(tick)
        end
        return
    end

    local block = asset.prop {width=6, height=6, damage_group=255}
    local id = asset.bind_placement(64, block)
    local instance, old, saved
    function game.on_start()
        assert(not pcall(function() game.on_tick = error end))
        assert(not pcall(function() world.on_prop = error end))
        assert(not pcall(function() net.on_client_message = error end))
        check_work()
        assert(lobby.role == "host" and lobby.slot == 0 and lobby.tick == "0")
        assert(lobby.seed == "57017" and lobby.hz == 60 and lobby.capacity == 5)
        assert(not pcall(timer.after, 0, error) and not pcall(timer.every, 1.5, error))
        assert(timer.cancel(timer.after(2^53-1, error)))
        assert(timer.cancel(timer.every(2^32, error)))
        assert(not pcall(timer.after, 2^53, error) and not pcall(timer.every, "1", error))
        assert(not pcall(timer.after, 1, 0) and not pcall(timer.cancel, -1))
        for _, slot in ipairs{-1, 5, 1.5, "0", false} do
            assert(not pcall(function() return player[slot] end))
            assert(not pcall(function() return input[slot] end))
            assert(not pcall(function() input[slot] = {} end))
        end
        assert(not pcall(function() player[0] = {} end))
        assert(not pcall(function() input[0] = nil end))
        local function invalid(sample, reason)
            local ok, message = pcall(function() input[0] = sample end)
            assert(not ok and message:find(reason, 1, true), message)
        end
        -- A caught error can become part of the recording. The same invalid
        -- sample must report the same field regardless of Lua hash order.
        invalid({left=1, y="1", tap="1"}, "input.left")
        invalid({tap="1", y="1", left=1}, "input.left")
        invalid({zz=3, unknown=2}, "unknown input field 'unknown'")
        invalid({left=1}, "input.left")
        invalid({tap="true"}, "input.tap")
        invalid({left=true, right=true}, "input.right")
        invalid({up=true, down=true}, "input.down")
        invalid({background=true}, "input.background")
        invalid({op="place", prop=95}, "unavailable placement")
        invalid({op="despawn"}, "despawn")
        invalid({unknown=true}, "unknown input field")
        invalid({[1]=true}, "field name")
        invalid({["op\0"]=true}, "field name")
        invalid({op="place"}, "input.prop")
        invalid({op="fill"}, "input.material")
        invalid({op="jump", tap=false}, "tap=true")
        invalid({op="drag", tap=true}, "tap=false")
        invalid({x=0/0}, "input.x")
        invalid({y="0"}, "input.y")
        invalid({radius=256}, "input.radius")
        invalid({prop=id}, "op='place'")
        invalid({material="wood"}, "op='fill'")
        assert(not pcall(function() world.input[4] = {} end))
        assert(not pcall(world.place_player, 4, 10, 20))
        assert(not pcall(world.remove_player, 4))
        assert(not pcall(world.place_player, 0, 1.5, 0))
        assert(not pcall(world.place_player, 0, 2147483643, 0))
        assert(not pcall(world.player_fits, 0, 2147483639))
        assert(world.player_fits(200, 400))
        assert(not pcall(world.spawn_material, "fog", 1, 1))
        assert(not pcall(world.spawn_material, "wood", 1, 1, 2^31))
        assert(not pcall(world.spawn_material, "air", 2147483648, 0))
        local released = asset.prop {width=1, height=1}
        released:release()
        assert(not pcall(world.spawn, released, 0, 0))
        assert(not pcall(world.spawn, block, 0, 0, "missing"))
        assert(not pcall(world.destroy, "0"))
        assert(not pcall(world.destroy, "18446744073709551616"))
        assert(world.material_name(9) == "smoke" and world.material_name(38) == "smoke")
        assert(world.material_name(39) == "fire" and world.material_name(98) == "fire")
        assert(not pcall(world.material_name, 99))
        for _, filter in ipairs{false, 1, {}, {group=0}, {group=256}, {group=1.5},
                                {group="1"}, {group=1, extra=true}, setmetatable({group=1}, {})} do
            local ok, message = pcall(world.props, filter)
            assert(not ok and message:find("group", 1, true), message)
        end
        assert(not pcall(world.count_material, "fog", 0, 0, 1, 1))
        for _, rect in ipairs{{0,0,0,1}, {1,2,3,-1}, {0,0,65536,65536}, {0,0,1,1.5},
                              {2^31-1,0,2,1}, {0,2^31-1,1,2}, {-2^31-1,0,1,1}} do
            assert(not pcall(world.cells, unpack(rect)))
            assert(not pcall(world.count_material, "air", unpack(rect)))
        end
        assert(not pcall(world.apply_force, "1", 0/0, 1))
        assert(not pcall(world.apply_force, "1", math.huge, 1))
        assert(not pcall(world.apply_force, "1", 1, -2^128))
        assert(not world.cell(-1, -1) and not world.chunk(2147483647,-2147483648))
        assert(#world.chunks() > 0)
        saved = world.chunk(100, 400)
        assert(world.cell(100, 400) == "air")
        world.spawn_material("rock", 100, 400, 2)
        world.spawn_material("air", 99, 400)
        world.spawn_material("wood", 100, 400)
        world.spawn_material("wood", -1, 400, 1)
        world.spawn_material("rock", -2147483648, 2147483647, 16)
        assert(world.cell(100, 400) == "air")
        instance = world.spawn(block, 200, 400)
        world.spawn_material("rock", 200, 400)
        world.apply_force(instance, 10, 0)
        world.place_player(0, 317, 571)
        input[0] = {left=true}
        local first = input[0]
        world.input[0] = {op="toggle_flight", right=true}
        assert(first.left and input[0].right and not input[0].left)
        input[0].right = false
        assert(not pcall(function() input[0] = {radius=0} end))
        assert(player[0].input.right and input[0].op == "toggle_flight")
        event("start")

        local cancelled
        timer.after(1, function(id, tick)
            assert(tick == "1" and not timer.cancel(id))
            assert(timer.cancel(cancelled) and not timer.cancel(cancelled))
            for i=1,100 do timer.after(2, function() end) end
            event("one")
        end)
        cancelled = timer.after(1, error)
        timer.every(2, function(id, tick)
            event("repeat" .. tick)
            if tick == "4" then
                assert(timer.cancel(id) and not timer.cancel(id))
            end
        end)
        timer.after(2, function() event("two") end)
        timer.after(5, function()
            world.spawn_material("wood", 120, 410)
            event("five")
        end)
    end

    function game.on_tick(tick)
        local expected = {"0,23", "0,63", "23,63"}
        local jobs = timer.work_slice(ready, 2)
        assert(table.concat(jobs, ",") == expected[tonumber(tick) % 3 + 1])
        assert(table.concat(timer.work_slice(ready, 2, tick), ",") == table.concat(jobs, ","))
        local p = world.player[0]
        assert(lobby.tick == tick and #world.players() == lobby.count)
        assert(not pcall(function() lobby.count = 4 end))
        assert(lobby["tick\0extra"] == nil)
        if tick == "1" then
            assert(not p.x and p.input.right and p.input.op == "toggle_flight")
        elseif tick == "2" then
            assert(world.cell(100, 400) == "rock" and world.cell(99, 400) == "air")
            assert(world.cell(0, 400) == "wood" and world.cell(1, 400) == "air")
            assert(world.cell(200, 400) == "air")
            assert(world.chunk(100, 400) ~= saved)
            assert(p.flying and p.x and p.damage == nil)
            assert(not world.player[1].x and world.player[1].input)
            world.place_player(1, 400, 450)
            world.input[1] = {op="toggle_flight", left=true}
            assert(world.player_fits(100, 400) == false)
            assert(world.player_fits(200, 400) == false)
            assert(world.player_fits(220, 400))
            local piece = world.props()[1]
            assert(piece.instance == instance and piece.vx > 0)
            old = piece.ref
            world.apply_force(piece.ref, 0, -5)
            world.input[0] = {op="place", prop=id, x=260, y=410}
        elseif tick == "3" then
            assert(world.player[1].flying and world.player[1].facing_left)
            world.remove_player(1)
            world.place_player(1, 420, 450)
            assert(not pcall(world.apply_force, old, 1, 1))
            assert(#world.props() == 2 and #world.props{group=1} == 0)
            local pieces = world.props{group=255}
            assert(#pieces == 2 and not pieces[2].instance)
            world.apply_force(pieces[2].ref, 10, 0)
            world.input[0] = {op="fill", material="water", x=170, y=430, radius=3}
        elseif tick == "4" then
            local fresh = world.player[1]
            assert(fresh.x == 420 and not fresh.flying and not fresh.facing_left)
            assert(world.props()[2].vx > 0)
            assert(world.cell(170, 430) == "water" and world.player_fits(170, 430))
            world.place_player(0, 400, 500)
            world.place_player(0, 350, 470)
            assert(world.player[0].x == p.x)
        elseif tick == "5" then
            assert(p.x == 350 and p.y == 470 and p.flying and p.vx == 0 and p.vy == 0)
            world.place_player(0, 400, 500)
            world.remove_player(0)
            world.input[0] = {right=true}
        elseif tick == "6" then
            assert(not p.x and net.lobby.count == 2)
            world.remove_player(0)
            world.place_player(0, 310, 475)
            assert(world.cell(120, 410) == "wood")
            assert(world.player[1].input.op == "kick" and not world.player[1].x)
        end
        event(tick)
        game.state = history()
    end
end

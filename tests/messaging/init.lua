dofile("../materials.lua")
game.name = "Messaging tests"

assert(not pcall(net.send_host, "hello", ""))
assert(not pcall(function() return net.topic.round end))
assert(not pcall(function() net.topic.round = 1 end))
assert(not pcall(function() net.topic = {} end))

local handlers = net.on_message
assert(handlers.unknown == nil)
assert(not pcall(function() net.on_message = {} end))
assert(not pcall(function() handlers.invalid = nil end))
assert(not pcall(function() return handlers["a\0b"] end))
assert(not pcall(rawset, handlers, "x", error))
assert(not pcall(pairs, handlers))

history = ""
function game.on_role(role)
    if role == "client" then
        function game.on_start()
            assert(type(handlers.reply) == "function")
            assert(not pcall(net.send_client, 1, "test", ""))
            assert(not pcall(net.broadcast, "test", ""))
            assert(not pcall(function() net.topic.round = "edit" end))
            initial = net.topic.round
            net.send_host("ask", "x\0" .. net.lobby.slot)
            net.send_host("empty", {flag=false})
        end

        function net.on_message.reply(reply)
            assert(reply.slot == net.lobby.slot)
            history = history .. "reply" .. reply.data .. ","
        end
        local reply = net.on_message.reply
        assert(type(reply) == "function")
        assert(not pcall(function() net.on_message.reply = error end))
        assert(net.on_message.reply == reply)

        function net.on_message.null(value)
            assert(value == data.null and net.topic.round == false)
            received_null = true
        end

        function net.on_host_message(topic, bytes)
            assert(net.lobby.role == "client")
            if topic == "t" then
                assert(bytes.confirmed and bytes.marker == data.null)
                bytes = bytes.tick
            end
            history = history .. topic .. bytes .. ","
        end

        function game.on_view(tick)
            latest = net.topic.round
            other = net.topic.other
            history = history .. "/" .. tick .. ","
        end
        return
    end

    function game.on_start()
        assert(not pcall(net.send_host, "test", ""))
        assert(not pcall(net.send_client, 0, "test", ""))
        assert(not pcall(net.send_client, 4, "test", ""))
        assert(not pcall(net.broadcast, "bad\0topic", ""))
        assert(not pcall(net.broadcast, "", ""))
        assert(not pcall(net.broadcast, "t", error))
        for _, key in ipairs({("a"):rep(256), "", "a\0b", 1, false, {}}) do
            assert(not pcall(function() net.topic[key] = true end))
            assert(not pcall(function() return net.topic[key] end))
        end
        assert(not pcall(function() net.on_message.late = error end))
        assert(net.on_message.late == nil)
        assert(net.topic.round == nil)
        net.topic.round = "round\0one"
        assert(net.topic.round == "round\0one")
    end

    function game.on_player_join(slot)
        history = history .. "+" .. slot
    end

    function game.on_player_leave(slot)
        history = history .. "-" .. slot
    end

    function net.on_client_message(slot, topic, bytes)
        assert(world.player[slot])
        if topic == "ask" then
            assert(bytes == "x\0" .. slot)
            timer.after(2, function()
                if world.player[slot] then net.send_client(slot, "reply", {slot=slot, data=bytes}) end
            end)
            net.send_client(slot, "private", tostring(slot))
        else
            assert(topic == "empty" and bytes.flag == false)
            bytes = ""
        end
        history = history .. slot .. topic
        game.state = game.state .. bytes
    end

    function game.on_tick(tick)
        if tick == "5" then
            net.topic.round = nil
        end
        net.broadcast("t", {tick=tick, confirmed=true, marker=data.null})
    end
end

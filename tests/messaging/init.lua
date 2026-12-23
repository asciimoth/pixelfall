game.name = "Messaging tests"

assert(not pcall(game.send_host, "hello", ""))
assert(not pcall(game.send_map, "hello", ""))
assert(not pcall(function() return game.topic.round end))
assert(not pcall(function() game.topic.round = 1 end))
assert(not pcall(function() game.topic = {} end))

local handlers = game.on_message
assert(handlers.unknown == nil)
assert(not pcall(function() game.on_message = {} end))
assert(not pcall(function() handlers.invalid = nil end))
assert(not pcall(function() return handlers["a\0b"] end))
assert(not pcall(rawset, handlers, "x", error))
assert(not pcall(pairs, handlers))

history = ""
function game.on_role(role)
    if role == "client" then
        function game.on_start()
            assert(type(handlers.reply) == "function")
            assert(not pcall(game.send_client, 1, "test", ""))
            assert(not pcall(game.send_map, "test", ""))
            assert(not pcall(game.broadcast, "test", ""))
            assert(not pcall(function() game.topic.round = "edit" end))
            initial = game.topic.round
            game.send_host("ask", "x\0" .. game.lobby.slot)
            game.send_host("empty", {flag=false})
        end

        function game.on_message.reply(reply)
            assert(reply.slot == game.lobby.slot)
            history = history .. "reply" .. reply.data .. ","
        end
        local reply = game.on_message.reply
        assert(type(reply) == "function")
        assert(not pcall(function() game.on_message.reply = error end))
        assert(game.on_message.reply == reply)

        function game.on_message.null(value)
            assert(value == game.null and game.topic.round == false)
            received_null = true
        end

        function game.on_host_message(topic, bytes)
            assert(game.lobby.role == "client")
            if topic == "t" then
                assert(bytes.confirmed and bytes.marker == game.null)
                bytes = bytes.tick
            end
            history = history .. topic .. bytes .. ","
        end

        function game.on_view(tick)
            latest = game.topic.round
            other = game.topic.other
            history = history .. "/" .. tick .. ","
        end
        return
    end

    game.map_generator("terrain")
    function game.on_start()
        assert(not pcall(game.send_host, "test", ""))
        assert(not pcall(game.send_client, 0, "test", ""))
        assert(not pcall(game.send_client, 4, "test", ""))
        assert(not pcall(game.broadcast, "bad\0topic", ""))
        assert(not pcall(game.broadcast, "", ""))
        assert(not pcall(game.broadcast, "t", error))
        assert(not pcall(game.send_map, "t", ("a"):rep(8189)))
        for _, key in ipairs({("a"):rep(256), "", "a\0b", 1, false, {}}) do
            assert(not pcall(function() game.topic[key] = true end))
            assert(not pcall(function() return game.topic[key] end))
        end
        assert(not pcall(function() game.on_message.late = error end))
        assert(game.on_message.late == nil)
        assert(game.topic.round == nil)
        game.topic.round = "round\0one"
        assert(game.topic.round == "round\0one")
        game.send_map("echo", "a\0b")
        assert(game.chunk_request(960, 64))
    end

    function game.on_player_join(slot)
        history = history .. "+" .. slot
    end

    function game.on_player_leave(slot)
        history = history .. "-" .. slot
    end

    function game.on_map_message(topic, bytes)
        if topic == "answer" then
            local reply = game.binary_decode(bytes)
            if game.player[reply.slot] then game.send_client(reply.slot, "reply", reply) end
        else
            history = history .. topic .. bytes
        end
    end

    function game.on_client_message(slot, topic, bytes)
        assert(game.player[slot])
        if topic == "ask" then
            assert(bytes == "x\0" .. slot)
            game.send_map("answer", game.json_encode({slot = slot, data = bytes}))
            game.send_client(slot, "private", tostring(slot))
        else
            assert(topic == "empty" and bytes.flag == false)
            bytes = ""
        end
        history = history .. slot .. topic
        game.state = game.state .. bytes
    end

    function game.on_tick(tick)
        if tick == "2" then
            game.send_map("idle", "")
        elseif tick == "5" then
            game.topic.round = nil
        end
        game.broadcast("t", {tick=tick, confirmed=true, marker=game.null})
    end
end

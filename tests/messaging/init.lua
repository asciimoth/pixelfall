game.name = "Messaging tests"

assert(not pcall(game.send_host, "hello", ""))
assert(not pcall(game.send_map, "hello", ""))
assert(not pcall(game.replica))

history = ""
function game.on_role(role)
    if role == "client" then
        function game.on_start()
            assert(not pcall(game.send_client, 1, "test", ""))
            assert(not pcall(game.send_map, "test", ""))
            assert(not pcall(game.broadcast, "test", ""))
            assert(not pcall(game.replica, "edit"))
            initial = game.replica()
            game.send_host("ask", "x\0" .. game.lobby().slot)
            game.send_host("empty", "")
        end

        function game.on_host_message(topic, bytes)
            assert(game.lobby().role == "client")
            if topic == "reply" then
                local reply = game.cbor_decode(bytes)
                assert(reply.slot == game.lobby().slot)
                bytes = reply.data
            end
            history = history .. topic .. bytes .. ","
        end

        function game.on_view(tick)
            latest = game.replica()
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
        assert(not pcall(game.broadcast, "t", 123))
        assert(not pcall(game.send_map, "t", ("a"):rep(4097)))
        assert(not pcall(game.replica, ("a"):rep(4097)))
        assert(game.replica() == "")
        game.replica("round\0one")
        assert(game.replica() == "round\0one")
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
            local slot = game.cbor_decode(bytes).slot
            if game.player(slot) then game.send_client(slot, "reply", bytes) end
        else
            history = history .. topic .. bytes
        end
    end

    function game.on_client_message(slot, topic, bytes)
        assert(game.player(slot))
        if topic == "ask" then
            assert(bytes == "x\0" .. slot)
            game.send_map("answer", game.json_encode({slot = slot, data = bytes}))
            game.send_client(slot, "private", tostring(slot))
        else
            assert(topic == "empty" and bytes == "")
        end
        history = history .. slot .. topic
        game.state(game.state() .. bytes)
    end

    function game.on_tick(tick)
        if tick == "2" then
            game.send_map("idle", "")
        elseif tick == "5" then
            game.replica("")
        end
        game.broadcast("t", tick)
    end
end

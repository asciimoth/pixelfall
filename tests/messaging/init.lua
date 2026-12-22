game.name = "Messaging tests"

assert(not pcall(game.send_host, "hello", ""))
assert(not pcall(game.send_map, "hello", ""))
assert(not pcall(game.replica, "round"))

history = ""
function game.on_role(role)
    if role == "client" then
        function game.on_start()
            assert(not pcall(game.send_client, 1, "test", ""))
            assert(not pcall(game.send_map, "test", ""))
            assert(not pcall(game.broadcast, "test", ""))
            assert(not pcall(game.replica, "round", "edit"))
            initial = game.replica("round")
            game.send_host("ask", "x\0" .. game.lobby().slot)
            game.send_host("empty", {flag=false})
        end

        game.on_message("reply", function(reply)
            assert(reply.slot == game.lobby().slot)
            history = history .. "reply" .. reply.data .. ","
        end)
        assert(not pcall(game.on_message, "reply", error))

        game.on_message("null", function(value)
            assert(value == game.null and game.replica("round") == false)
            received_null = true
        end)

        function game.on_host_message(topic, bytes)
            assert(game.lobby().role == "client")
            if topic == "t" then
                assert(bytes.confirmed and bytes.marker == game.null)
                bytes = bytes.tick
            end
            history = history .. topic .. bytes .. ","
        end

        function game.on_view(tick)
            latest = game.replica("round")
            other = game.replica("other")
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
        assert(not pcall(game.send_map, "t", ("a"):rep(4097)))
        assert(not pcall(game.replica, ("a"):rep(64), true))
        assert(not pcall(game.replica, "", 1))
        assert(not pcall(game.replica, "a\0b", 1))
        assert(not pcall(game.replica))
        assert(not pcall(game.on_message, "late", error))
        assert(game.replica("round") == nil)
        game.replica("round", "round\0one")
        assert(game.replica("round") == "round\0one")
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
            local reply = game.cbor_decode(bytes)
            if game.player(reply.slot) then game.send_client(reply.slot, "reply", reply) end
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
            assert(topic == "empty" and bytes.flag == false)
            bytes = ""
        end
        history = history .. slot .. topic
        game.state(game.state() .. bytes)
    end

    function game.on_tick(tick)
        if tick == "2" then
            game.send_map("idle", "")
        elseif tick == "5" then
            game.replica("round", nil)
        end
        game.broadcast("t", {tick=tick, confirmed=true, marker=game.null})
    end
end

return function()
    assert(not pcall(game.send_main, "outside", ""))
    local received
    function game.on_main_message(topic, bytes)
        assert(not pcall(game.send_main, "bad", {}))
        if topic == "fail" then error("worker message failed") end
        if topic == "echo" then received = bytes end
        if topic == "answer" then bytes = game.binary_encode(game.json_decode(bytes)) end
        game.send_main(topic, bytes)
        if topic == "m" then assert(not pcall(game.send_main, "x", "")) end
    end

    return function(chunk, x, y)
        if x == 0 and y == 0 then
            game.send_main("origin", "")
        elseif x == 960 and y == 64 then
            -- Restoring a checkpoint regenerates the loaded tiles in a fresh VM.
            game.send_main("tile", received or "")
        end
    end
end

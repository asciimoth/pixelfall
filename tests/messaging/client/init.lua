game.name = "Client replies"

function game.on_event(e)
    -- Leave ten bytes for two small replies in this view's acknowledgment.
    game.send_host("k", e.key:rep(8175))
end

function game.on_message.ask(value)
    assert(value == 42)
    game.send_host("a", value)
end
assert(not pcall(function() game.on_message.ask = error end))

function game.on_host_message(topic, value)
    assert(topic == "other" and value == game.null)
    game.send_host("b", nil)
end

function game.on_view(tick)
    -- The first reply is full. The third view is a read-only station.
    if tick == "1" or tick == "3" then
        assert(not pcall(game.send_host, "v", true))
    else
        game.send_host("v", true)
    end
    -- A client without a controller cannot submit even its own sample.
    assert(not pcall(function() game.input[game.lobby.slot] = {} end))
end

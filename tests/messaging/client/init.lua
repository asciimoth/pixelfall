dofile("../../materials.lua")
game.name = "Client replies"

function window.on_event(e)
    -- Leave ten bytes for two small replies in this view's acknowledgment.
    net.send_host("k", e.key:rep(8175))
end

function net.on_message.ask(value)
    assert(value == 42)
    net.send_host("a", value)
end
assert(not pcall(function() net.on_message.ask = error end))

function net.on_host_message(topic, value)
    assert(topic == "other" and value == data.null)
    net.send_host("b", nil)
end

function game.on_view(tick)
    -- The first reply is full. The third view is a read-only station.
    if tick == "1" or tick == "3" then
        assert(not pcall(net.send_host, "v", true))
    else
        net.send_host("v", true)
    end
    -- A client without a controller cannot submit even its own sample.
    assert(not pcall(function() world.input[net.lobby.slot] = {} end))
end

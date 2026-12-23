local topic = game.topic
local read_hp = game.topic_reader("hp")
local key = ("k"):rep(255)

game.on_message("hp", error)

local function check_error_location()
    local ok, message = pcall(function() return topic[""] end)
    assert(not ok and message:match("topics%.lua:%d+: invalid topic"), message)
end

function game.on_start()
    assert(not pcall(pairs, topic))
    assert(not pcall(rawset, topic, "hp", 10))
    assert(not pcall(read_hp))
    check_error_location()

    topic.hp = {A = 10, B = 100}
    topic["hp.A"] = 50
    assert(topic["hp"].A == 10 and topic.A == nil)
    topic.hp.A = 20
    assert(topic.hp.A == 10 and topic["hp.A"] == 50)
    local hp = topic.hp
    hp.A = 9
    topic.hp = hp
    check_error_location()

    -- Two bytes of binary framing put these on opposite sides of the scratch limit.
    for n = 254, 255 do
        local value = ("x"):rep(n)
        topic[key] = value
        assert(topic[key] == value)
    end
end

function game.on_tick(tick)
    local hp = topic.hp
    assert(hp.A == 9 and hp.B == 100)
    topic.hp = {B = 100, A = 9}
    topic.missing = nil
    if tick == "3" then
        topic.hp = nil
        assert(topic.hp == nil and topic["hp.A"] == 50)
    end
end

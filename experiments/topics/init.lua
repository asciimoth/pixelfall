game.name = "Topic benchmark"

local hp = {A = 10, B = 100}
function game.on_start()
    game.topic.hp = hp
    game.topic.score = 100
end

local function read_health()
    local total = 0
    for i = 1, iterations do total = total + game.topic.hp.A end
    assert(total == iterations * 10)
end

local populated = false
function game.on_tick(tick)
    if scenario == "read number" then
        local total = 0
        for i = 1, iterations do total = total + game.topic.score end
        assert(total == iterations * 100)
    elseif scenario == "read table field" then
        read_health()
    elseif scenario == "read pending table" then
        game.topic.hp = {A = 10, B = tonumber(tick)}
        read_health()
    elseif scenario == "write number" then
        for i = 1, iterations do game.topic.score = i end
        assert(game.topic.score == iterations)
    elseif scenario == "write table" then
        for i = 1, iterations do
            hp.B = i
            game.topic.hp = hp
        end
        assert(game.topic.hp.B == iterations)
    else
        -- Populate during warmup, outside the measured callbacks.
        if not populated then
            for i = 1, 4096 do game.topic["extra." .. i] = i end
            populated = true
        end
        if scenario == "unchanged tick" then
            game.topic.score = 100
        else
            assert(scenario == "changed tick")
            game.topic.score = tonumber(tick)
        end
    end
end

-- A continuous, horizontally tiled sunset behind the surface settlement.
return function(seed)
    local sky = game.canvas(1440, 480)
    local function roll(i, n) return game.random_int(seed, i, n) end
    sky:circle(411, 150, 36, 0xffe5ac)
    sky:circle(411, 150, 31, 0xfff6b0)
    for i = 1, 42 do
        local x, y = roll(i, 1440), 88 + roll(i+50, 84)
        sky:rect(x, y, roll(i+100, 50) + 24, 2, 0xffe5ac)
        sky:rect(x+10, y-2, roll(i+150, 31) + 12, 2, 0xffe5ac)
    end

    for i, color in ipairs({0x655479, 0x3e4266, 0x222e50, 0x11192c}) do
        local ridge = game.canvas(1440, 1)
        ridge:noise(game.seed_word(seed, i), 124, 6)
        for x = 0, 1439 do
            local y = 184 + 27*i - math.floor((ridge:get(x, 0) % 256) * 0.35)
            sky:line(x, y, x, 479, color)
            if i >= 3 and x % 5 == 0 then
                local h = 10 + roll(x + 1440*i, 42)
                for j = 0, h do
                    local r = math.floor(j / 7) + j % 4
                    sky:line(x-r, y-h+j, x+r, y-h+j, color)
                end
            end
        end
    end

    for i = 0, 11 do
        local tile = sky:crop(i % 6 * 240, math.floor(i / 6) * 240, 240, 240)
        game.texture_binding.sky[7+i] = game.image(tile:indexed(), 240, 240, "hills" .. i, true)
    end
end

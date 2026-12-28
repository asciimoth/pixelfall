world.define_materials {
  prop="wood",
  materials={
    {name="rock", type="solid", color=0x495573},
    {name="wood", type="solid", color=0xbb663e, float=true, detach_min_pixels=4},
    {name="sand", type="powder", color=0xffbb4d},
    {name="water", type="liquid", color=0x118adc, alpha=175, quench=true},
  },
}

game.name = "Depths"
game.seed = 713
window.margin_top, window.margin_bottom = 22, 20
window.frame_details = true
window.refresh_on_draw = true

local gates = {
    {320, 627, "PINEBRIDGE", 0x96e0a7, "BRIDGE"},
    {336, 1008, "THE MINT", 0xffd282, "MINT"},
    {-608, 1370, "GLASS REEF", 0x7ddbf7, "REEF"},
    {1056, 1570, "RED FOUNDRY", 0xff926f, "FOUNDRY"},
}

function game.on_world(seed)
    game.rules_version = "depths-4"
    require("sky")(seed)
    require("world")(seed, gates)

    function game.on_tick()
        for _, player in ipairs(world.players()) do
            local input = player.input
            local gate = input and input.op == "custom" and gates[input.radius]
            if not player.x or gate then
                gate = gate or gates[1]
                world.place_player(player.slot, gate[1] - 3, gate[2] - 5)
                if not player.flying then world.input[player.slot] = {op="toggle_flight"} end
            end
        end
    end
end

local keys, button, x, y = {}
function window.on_event(e)
    if e.kind == "key_down" and e.key == "Escape" then return true end
    if e.kind == "blur" or not e.editable then
        keys, button = {}, nil
        return
    end
    if e.kind == "key_down" and not e.repeated then
        keys[e.key] = true
        local index = tonumber(e.key)
        if gates[index] then window.press {op="custom", radius=index} end
    elseif e.kind == "key_up" then
        keys[e.key] = nil
    elseif e.kind == "button_down" and e.in_view then
        button = e.button
    elseif e.kind == "button_up" then
        button = nil
    end
    x, y = nil, nil
    if e.in_view then
        x, y = e.world_x, e.world_y
    end
end

function window.on_sample(s)
    if s.demo and s.step % (s.hz * 4) == 0 and s.pending == 0 then
        window.press {op="custom", radius=1 + math.floor(s.step / (s.hz * 4)) % #gates}
    end
    local sample = {hide_cursor=true}
    if keys.A ~= keys.D then sample.left, sample.right = keys.A, keys.D end
    if keys.W ~= keys.S then sample.up, sample.down = keys.W, keys.S end
    if x and (button == 1 or button == 3) then
        sample.x, sample.y = x, y
        if button == 1 then
            sample.op, sample.radius = "erase", 9
        else
            sample.op, sample.material, sample.radius = "fill", "water", 4
        end
    end
    return sample
end

function window.on_draw(f, ui)
    if f.connecting then return end
    local player = f.players[f.slot + 1]
    local baseline = f.top + f.height
    ui.rect(0, 0, f.width, f.top, 0x0b1022)
    ui.rect(0, baseline, f.width, f.bottom, 0x0b1022)
    for i, gate in ipairs(gates) do
        local left = math.floor((i - 1) * f.width / #gates)
        local width = math.floor(i * f.width / #gates) - left
        local label = i .. "  " .. (f.width < 480 and gate[5] or gate[3])
        local active = player and player.world_x and math.abs(player.world_x - gate[1]) < 300
            and math.abs(player.world_y - gate[2]) < 180
        if active then
            ui.rect(left, 0, width, f.top, 0x202c43)
            ui.rect(left, f.top - 2, width, 2, gate[4])
        end
        ui.text(left + math.floor((width - 8 * #label) / 2), 7, label, gate[4])
    end
    local controls = "WASD FLY   LMB DIG   RMB WATER   1-4 TRAVEL"
    ui.text(10, baseline + 6, controls, 0xa9c1d5)
    if player and player.world_x then
        local coords = string.format("%d, %d", player.world_x, player.world_y)
        local left = f.width - 10 - 8 * #coords
        if left >= 26 + 8 * #controls then
            ui.text(left, baseline + 6, coords, 0xffd282)
        end
    end
    if f.y >= f.top and f.y < baseline then
        ui.ring(math.floor(f.x), math.floor(f.y), button == 3 and 4 or 9, 0xffffff)
    end
end

game.name = "Console test"
game.render_world = false
game.debug_render = true
game.text_input = true
print("startup output")

local captured = false
total = 40

function game.on_motion()
    assert(not captured)
end

function game.on_event(e)
    assert(e.key ~= "F8")
    if e.kind == "blur" then
        captured = true
        assert(not pcall(game.window.text_area, 2147483647, 0, 1, 1, 0))
        game.window.text_area(10, 20, 40, 20, 1)
    elseif e.kind == "focus" then
        captured = false
    elseif e.kind == "text" then
        assert(not captured and e.text == "q")
        return true
    elseif captured then
        assert(e.kind == "resize" or e.kind == "shutdown")
    else
        assert(e.key ~= "X" and e.kind ~= "button_up")
    end
end

function game.on_sample()
    assert(not captured)
end

function game.on_draw(f, ui)
    -- The opaque UI requests diagnostics independently of world rendering
    -- and player details. Exercise off, on and back off on successive frames.
    assert(f.players == nil and f.pending == nil)
    assert(not f.debug_right and not f.debug_bottom)
    if game.frame_metrics then
        assert(f.active and f.active_cells and f.step_us and f.bytes_sec and f.rtt)
    else
        assert(not (f.active or f.active_cells or f.step_us or f.bytes_sec or f.rtt))
    end
    game.frame_metrics = not game.frame_metrics
    assert(not game.window.key_down.F8)
    if captured then
        assert(not f.focused and f.x == -1 and f.y == -1)
    end
    assert(not game.window.mouse_down[1] and not game.window.key_down.X)
    ui.rect(0, 0, f.width, f.height, 0x930000)
    if total == 42 then ui.rect(0, 300, 80, 10, 0x00ff00) end
    if total == 44 then ui.rect(0, 300, 80, 10, 0x0000ff) end
    ui.push_clip(0, 0, 1, 1)
end

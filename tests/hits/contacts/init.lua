game.name = "Contact sources"

local box = game.prop {width=6, height=6}
local instance
function game.on_start()
    instance = game.spawn(box, 61, 56)
end

local ink = game.image("J", 1, 1)
assert(not pcall(game.bind_projectile, box))
for _, burning in ipairs({false, true}) do
    local arrow = game.prop {
        image=ink, width=9, height=3, layer="background", speed=12, burning=burning,
    }
    assert(not pcall(game.bind_placement, 64, arrow))
    game.bind_projectile(arrow)
    assert(not pcall(game.bind_projectile, arrow))
    arrow:release()
end
ink:release()

game.damage_sources.players = {"impact", "arrow"}
function game.damage_handlers.players(e)
    assert(e.target == "player" and not e.manual and e.amount == 1)
    if e.kind == "impact" then
        assert(e.slot == 1 and e.source_piece > 0 and e.source_instance == instance)
        assert(e.source_slot == nil and e.burning == nil)
        game.state = game.state .. "I"
    else
        assert(e.kind == "arrow" and e.slot == 3 and e.source_slot == 2)
        assert(e.source_piece == nil and e.source_instance == nil)
        assert(type(e.burning) == "boolean")
        game.state = game.state .. (e.burning and "F" or "A")
    end
end

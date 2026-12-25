dofile("../../materials.lua")
game.name = "Contact sources"

local box = asset.prop {width=6, height=6}
local instance
function game.on_start()
    instance = world.spawn(box, 61, 56)
end

local ink = asset.image("J", 1, 1)
assert(not pcall(asset.bind_projectile, box))
for _, burning in ipairs({false, true}) do
    local arrow = asset.prop {
        image=ink, width=9, height=3, layer="background", speed=12, burning=burning,
    }
    assert(not pcall(asset.bind_placement, 64, arrow))
    asset.bind_projectile(arrow)
    assert(not pcall(asset.bind_projectile, arrow))
    arrow:release()
end
ink:release()

world.damage_sources.players = {"impact", "arrow"}
function world.damage_handlers.players(e)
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

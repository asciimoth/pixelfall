local image = game.image("C\0", 2, 1)
assert(not pcall(game.image, "C", 1, 1, nil, true))
assert(not pcall(game.prop, {image=image, sample="repeat"}))
assert(not pcall(game.prop, {image=image, liquid="fog", volume=1}))
assert(not pcall(game.prop, {image=image, liquid="oil", volume=1, fill=1}))
assert(not pcall(game.prop, {image=image, anchor="bottom", spin=true}))

local background = game.prop {image=image, layer="background"}
assert(not pcall(game.bind_placement, 254, background, true))
background:release()
assert(not pcall(game.bind_placement, 254, background))

local block = game.prop {mask=image, image=image}
image:release()
assert(not pcall(game.prop, {mask=image}))
assert(not pcall(game.publish, "released", image))

-- A name collision must leave both the placement ID and catalog usable.
local taken = game.texture_add("preview-254", "J", 1, 1)
assert(not pcall(game.bind_placement, 254, block, true))
assert(game.texture_count() == 1 and game.texture_get(taken) == "J")
assert(game.texture_remove(taken))
function game.on_world()
    assert(game.bind_placement(254, block, true) == 254)
    block:release()
    collectgarbage()
    assert(game.texture_get("preview-254") == "C\0")
end

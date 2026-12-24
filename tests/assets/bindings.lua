local image = asset.image("C\0", 2, 1)
assert(not pcall(asset.image, "C", 1, 1, nil, true))
assert(not pcall(asset.prop, {image=image, sample="repeat"}))
assert(not pcall(asset.prop, {image=image, liquid="fog", volume=1}))
assert(not pcall(asset.prop, {image=image, liquid="oil", volume=1, fill=1}))
assert(not pcall(asset.prop, {image=image, anchor="bottom", spin=true}))

local background = asset.prop {image=image, layer="background"}
assert(not pcall(asset.bind_placement, 254, background, true))
background:release()
assert(not pcall(asset.bind_placement, 254, background))

local block = asset.prop {mask=image, image=image}
image:release()
assert(not pcall(asset.prop, {mask=image}))
assert(not pcall(asset.publish, "released", image))

-- A name collision must leave both the placement ID and catalog usable.
local taken = texture.add("preview-254", "J", 1, 1)
assert(not pcall(asset.bind_placement, 254, block, true))
assert(texture.count() == 1 and texture.get(taken) == "J")
assert(texture.remove(taken))
function game.on_world()
    assert(asset.bind_placement(254, block, true) == 254)
    block:release()
    collectgarbage()
    assert(texture.get("preview-254") == "C\0")
end

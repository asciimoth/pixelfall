game.name = "Material lab"
local define = world.define_materials
local wall = {name="slate", type="solid", color=0x415363, alpha=92, hit="dust", melt="melt",
              crack=2, shard_material="dust", shard_min_pixels=6}
local bad = {
    {materials={wall}},
    {materials={{name="air", type="solid"}}},
    {materials={{name="dup", type="liquid"}, {name="dup", type="gas"}}},
    {materials={{name="x", type="gas", lifetime=256, expire="air"}, wall}},
    {materials={{name="x", type="solid", density=0}}},
    {materials={{name="x", type="solid", pattern="missing"}}},
    {materials={{name="x", type="liquid", pattern="brick"}}},
    {materials={{name="x", type="solid", flammable=true}}},
    {materials={{name="x", type="solid", conduct=true}}},
    {materials={{name="x", type="liquid", conduct=true, melt="x"}}},
    {materials={{name="x", type="solid", heat_cost=239}}},
    {materials={{name="x", type="solid", detach_min_pixels=0}}},
    {materials={{name="x", type="solid", detach_min_pixels=2049}}},
    {materials={{name="x", type="solid", detach_min_pixels=2.5}}},
    {materials={{name="x", type="liquid", detach_min_pixels=4}}},
    {materials={{name="x", type="solid", no_cut_prop=true, detach_min_pixels=4}}},
    {materials={{name="x", type="solid", hardness=0}}},
    {materials={{name="x", type="solid", hardness=256}}},
    {materials={{name="x", type="solid", hardness=1.5}}},
    {materials={{name="x", type="solid", deform=1}}},
    {materials={{name="x", type="solid", crack=1}}},
    {materials={{name="x", type="solid", crack=17}}},
    {materials={{name="x", type="solid", crack=2.5}}},
    {materials={{name="x", type="solid", crack=2, deform=true}}},
    {materials={{name="x", type="powder", crack=2}}},
    {materials={{name="x", type="solid", crack=2, shard_material="air"}}},
    {materials={{name="x", type="solid", crack=2, shard_material="x"}}},
    {materials={{name="x", type="solid", shard_material="dust"}, {name="dust", type="powder"}}},
    {materials={{name="x", type="solid", crack=2, shard_min_pixels=10}}},
    {materials={{name="x", type="solid", crack=2, shard_material="dust", shard_min_pixels=0},
                {name="dust", type="powder"}}},
    {materials={{name="x", type="liquid", hardness=2}}},
    {materials={{name="x", type="powder", deform=true}}},
    {materials={{name="x", type="liquid", cool="y", conduct=true, lifetime=2, expire="air"},
                {name="y", type="solid", melt="x", conduct=true}}},
    {materials={{name="x", type="liquid", cool="y", conduct=true},
                {name="y", type="solid", melt="x"}}},
    {materials={{name="x", type="gas", lifetime=2}}},
    {materials={{name="x", type="solid", tags={"foo"}}}},
    {materials={{name="x", type="solid"}}, reactions={{source="x", target="#bad", self="air"}}},
}
for _, spec in ipairs(bad) do assert(not pcall(define, spec)) end
-- The selector prefix is separate from the 47-byte tag name.
local last_tag = string.rep("z", 47)
local spec = {
    tags={"solvent", "fragile", "organic", "susceptible", "immune", "slippery"},
    players={{tags={"susceptible"}}, {tags={"immune", "slippery"}}},
    materials={
        {name="mist", type="gas", color=0xaaddff},
        {name="foaming", type="liquid", lifetime=3, expire="mist", density=24},
        wall,
        {name="dust", type="powder", color=0x883344, melt="melt"},
        {name="melt", type="liquid", lifetime=4, expire="slate", cool="slate"},
        {name="flux", type="liquid", tags={"solvent"}, density=210},
        {name="fiber", type="solid", tags={"organic"}, detach_min_pixels=4},
        {name="heater", type="solid", hot=true, detach_min_pixels=2},
    },
    reactions={{source="#solvent", target="#organic", other="dust", self="mist"}},
    contacts={
        {source="#solvent", prop="fragile", effect="erase"},
        {source="slate", prop="fragile", effect="erase"},
        {source="mist", player="susceptible", effect="burn"},
        {source="#" .. last_tag, player="immune", effect="burn"},
    },
}
-- Exercise the final brush opcode, timer byte and tag bit together.
for i = #spec.tags + 1, 63 do spec.tags[i] = "group_" .. i end
spec.tags[64] = last_tag
for i = #spec.materials + 1, 252 do
    spec.materials[i] = {name="base_" .. i, type="liquid", lifetime=255, expire="mist"}
end
spec.materials[253] = {name="last", type="gas", lifetime=255, expire="air", tags={last_tag}}
spec.reactions[2] = {source="#" .. last_tag, target="fiber", other="air"}
spec.reactions[3] = {source="fiber", target="#" .. last_tag, other="mist"}
spec.materials[254] = {name="overflow", type="gas"}
assert(not pcall(define, spec))
spec.materials[254] = nil
define(spec)
assert(world.material_byte("last") == 253 and world.material_name(253) == "last")
assert(not pcall(world.material_name, 254))
assert(not pcall(define, {}))
assert(not pcall(world.material_byte, "water"))
assert(world.material_name(2) == "foaming" and world.material_byte("foaming") == 2)

function game.on_world()
    assert(not pcall(asset.prop, {width=2, height=2, material="dust"}))
    assert(not pcall(asset.prop, {width=2, height=2, material="slate", tags={"unknown"}}))
    local prop = asset.prop {width=8, height=6, material="slate", tags={"fragile"},
                             liquid="flux", volume=4}
    asset.bind_placement(64, prop)
    world.map_generator {
        {kind="fill", x=20, y=20, width=1, height=1, material="last"},
        {kind="landscape", surface=100, amplitude=0, material="fiber"},
        {kind="reservoir", x=64, y=0, width=64, height=64, lining="slate",
         material="flux", sand=4, sediment="dust"},
        {kind="image", source=asset.image("Jg",2,1), palette={J="flux",g="slate"}},
        {kind="lua", x=0,y=0,width=1,height=1, generate=function(chunk)
            chunk:fill("foaming", 2, 0, 2, 1)
            assert(chunk:material(2, 0) == "foaming")
        end},
    }
end

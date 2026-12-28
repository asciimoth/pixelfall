-- Both roles compile the same ordered definitions. Only the host simulates them.
local materials = {
  {name="rock", type="solid", hardness=2, crack=2, color=0x495573,
   pattern="brick", surface=0x98a4b8},
  {name="wood", type="solid", hardness=1, color=0xbb663e, pattern="plank", surface=0xffca80,
   float=true, detach_min_pixels=4, burn="fire", one_in=24, tags={"corrodible"}},
  {name="sand", type="powder", color=0xffbb4d, melt="liquid_glass", heat_cost=144},
  {name="water", type="liquid", color=0x118af0, surface=0x90faff, alpha=145,
   quench=true, melt="steam", cool="ice", tags={"wet", "wash"}},
  {name="blood", type="liquid", color=0xba1236, surface=0xf32542, alpha=218, quench=true, stain="K", edge="k", tags={"wet"}},
  {name="oil", type="liquid", color=0x78682b, density=80, burn="fuse", tags={"slippery"}},
  {name="fuse", type="explosive", color=0xfff4ae},
  {name="ember", type="source", color=0xff7530, hot=true, tags={"scorching"}},
  {name="smoke", type="gas", color=0xb4b2bf, alpha=110, lifetime=30, expire="air"},
  {name="fire", type="gas", color=0xff492e, hot=true, lifetime=60, expire="smoke", tags={"scorching"}},
}

-- These samples appear in the toolbar and the room map.
local samples = {
  {name="coal", type="powder", color=0x242238, burn="burning_powder", one_in=5},
  {name="wine", type="liquid", color=0x9f3474, alpha=200, density=100, random=false,
   stain="r", stain_one_in=8, burn="fire", one_in=12},
  {name="steel", type="solid", hardness=3, deform=true, color=0x8fa1b8,
   conduct=true, melt="molten_steel", tags={"corrodible"}},
  {name="rust", type="powder", color=0xb04c28},
  {name="lava", type="liquid", color=0xff641f, density=180, hot=true, random=false,
   cool="rock", tags={"scorching"}},
  {name="acid", type="liquid", color=0xa9ee40, density=110, alpha=210, random=false,
   lifetime=255, expire="air"},
  {name="salt", type="powder", color=0xfaffef},
  {name="brine", type="liquid", color=0x51cccf, alpha=185, density=108, quench=true,
   random=false, tags={"wet"}},
  {name="glass", type="solid", hardness=2, crack=2, shard_material="shards",
   color=0xb8fcff, alpha=95, hit="shards", melt="liquid_glass", heat_cost=144},
  {name="shards", type="powder", color=0x9de6e4, alpha=160, melt="liquid_glass", heat_cost=144},
  {name="liquid_glass", type="liquid", color=0xffae54, density=170, random=false,
   lifetime=75, expire="glass", cool="glass", melt="liquid_glass"},
  {name="liquid_propane", type="liquid", color=0x98afff, density=58, random=false,
   lifetime=240, expire="propane", burn="fire", melt="propane"},
  {name="propane", type="gas", color=0xb1a3ef, alpha=100, burn="fire", cool="liquid_propane"},
  {name="ice", type="solid", crack=8, shard_material="snow", float=true,
   color=0x65c5ff, surface=0xe0faff, alpha=95,
   hit="snow", melt="water", heat_cost=16, tags={"frozen", "slippery"}},
  {name="snow", type="powder", color=0xe8f5ff, density=90, melt="water", heat_cost=16, cool="ice", tags={"frozen"}},
  {name="limestone", type="solid", color=0xc8b581, melt="quicklime", tags={"carbonate"}},
  {name="quicklime", type="powder", color=0xffeeb5},
  {name="slaked_lime", type="powder", color=0xd4dfbf, melt="quicklime"},
  {name="mortar", type="solid", color=0x919285, hit="sand", tags={"carbonate"}},
  {name="clay", type="powder", color=0xd88361, melt="brick"},
  {name="brick", type="solid", color=0xb44e3e, surface=0xfdaa76, pattern="brick"},
  {name="molten_steel", type="liquid", color=0xffec95, density=180, conduct=true,
   random=false, cool="steel", tags={"scorching"}},
  {name="soil", type="solid", no_cut_prop=true, color=0x8a603e, tags={"corrodible"}},
  {name="potassium_salt", type="powder", color=0xd8baff,
   melt="molten_potassium_salt", burn="molten_potassium_salt"},
}

for _, sample in ipairs(samples) do materials[#materials+1] = sample end

-- Flammable powders can share this stage and keep falling as they burn.
materials[#materials+1] = {name="burning_powder", type="powder", color=0xe87527,
                          hot=true, lifetime=120, expire="fire", tags={"scorching"}}

-- A quenched flame makes a short puff. Steam condenses against ice.
materials[#materials+1] = {name="mist", type="gas", color=0xc6e7fa, alpha=110,
                          lifetime=30, expire="air", cool="water"}
materials[#materials+1] = {name="steam", type="gas", color=0xd1f6ff, alpha=140,
                          cool="water"}
materials[#materials+1] = {name="carbon_dioxide", type="gas", color=0xb9efcb, alpha=100,
                          lifetime=90, expire="air"}
materials[#materials+1] = {name="molten_potassium_salt", type="liquid", color=0xff88dc,
                          density=140, random=false, cool="potassium_salt",
                          melt="potassium_salt_vapor", burn="potassium_salt_vapor",
                          tags={"accelerant"}}
materials[#materials+1] = {name="potassium_salt_vapor", type="gas", color=0xedbaff, alpha=150,
                          lifetime=24, expire="air", tags={"accelerant"}}

world.define_materials {
  materials=materials, prop="wood", flame="fire", vapor="mist",
  tags={"wet", "scorching", "corrodible", "mortal", "frozen", "carbonate", "accelerant",
        "slippery", "wash"},
  players={{tags={"mortal"}}},
  reactions={
    -- Keep abundant water and sand on the target side. Only sources scan neighbors.
    {source="lava", target="#wet", self="rock", other="steam"},
    {source="lava", target="#frozen", self="rock", other="steam"},
    {source="liquid_glass", target="#wet", self="shards", other="steam"},
    {source="burning_powder", target="#wet", self="coal", other="steam"},
    -- Cold grains mix safely. Blasts melt nearby salt and ignite the next grains.
    {source="burning_powder", target="potassium_salt", self="fuse", other="molten_potassium_salt"},
    {source="burning_powder", target="#accelerant", self="fuse", other="air"},
    {source="#accelerant", target="coal", self="air", other="fuse"},
    {source="#accelerant", target="wood", self="air", other="fire"},
    {source="#accelerant", target="wine", self="air", other="fire"},
    {source="#accelerant", target="liquid_propane", self="air", other="fire"},
    {source="#accelerant", target="propane", self="air", other="fire"},
    {source="#accelerant", target="oil", self="air", other="fuse"},

    {source="salt", target="#frozen", self="air", other="brine"},
    {source="steam", target="ice", self="water"},
    {source="propane", target="ice", self="liquid_propane"},

    -- A lime kiln, mortar and the return trip from lime to limestone.
    {source="quicklime", target="water", self="slaked_lime", other="steam"},
    {source="slaked_lime", target="sand", self="mortar", other="mortar"},
    {source="slaked_lime", target="carbon_dioxide", self="limestone", other="water"},
    {source="acid", target="#carbonate", self="brine", other="carbon_dioxide"},
    {source="acid", target="slaked_lime", self="brine", other="water"},
    {source="acid", target="quicklime", self="brine", other="steam"},
    {source="fire", target="carbon_dioxide", self="air"},

    {source="acid", target="#corrodible", other="air", one_in=3},
    {source="acid", target="water", self="water", one_in=50},
    {source="salt", target="water", self="air", other="brine"},
    {source="steel", target="water", self="rust", one_in=180},
    {source="steel", target="brine", self="rust", one_in=12},
    -- Sand passes through flames intact. Lava and the heat brush still melt it.
    {source="fire", target="sand", other="sand"},
  },
  contacts={
    {source="#scorching", player="mortal", effect="burn"},
    {source="#wet", player="mortal", effect="quench"},
  },
}
return samples

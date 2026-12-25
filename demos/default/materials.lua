-- Both roles compile the same ordered definitions. Only the host simulates them.
local materials = {
  {name="rock", type="solid", color=0x495573, pattern="brick", surface=0x98a4b8},
  {name="wood", type="solid", color=0xbb663e, pattern="plank", surface=0xffca80, float=true, burn="fire", one_in=24, tags={"corrodible"}},
  {name="sand", type="powder", color=0xffbb4d, melt="liquid_glass"},
  {name="water", type="liquid", color=0x118af0, surface=0x90faff, alpha=145, quench=true, tags={"wet"}},
  {name="blood", type="liquid", color=0xba1236, surface=0xf32542, alpha=218, quench=true, stain="K", edge="k", tags={"wet"}},
  {name="oil", type="liquid", color=0x78682b, density=80, burn="fuse"},
  {name="fuse", type="explosive", color=0xfff4ae},
  {name="ember", type="source", color=0xff7530, hot=true, tags={"scorching"}},
  {name="smoke", type="gas", color=0xb4b2bf, alpha=110, lifetime=30, expire="air"},
  {name="fire", type="gas", color=0xff492e, hot=true, lifetime=60, expire="smoke", tags={"scorching"}},
}

-- The toolbar and map share the order and colors of these samples.
local samples = {
  {name="coal", type="powder", color=0x242238, burn="burning_powder", one_in=5},
  {name="wine", type="liquid", color=0x9f3474, alpha=200, density=100, random=false,
   stain="r", stain_one_in=8, burn="fire", one_in=12},
  {name="steel", type="solid", color=0x8fa1b8, tags={"corrodible"}},
  {name="rust", type="powder", color=0xb04c28},
  {name="lava", type="liquid", color=0xff641f, density=180, hot=true, random=false,
   cool="rock", tags={"scorching"}},
  {name="acid", type="liquid", color=0xa9ee40, density=110, alpha=210, random=false},
  {name="salt", type="powder", color=0xfaffef},
  {name="brine", type="liquid", color=0x51cccf, alpha=185, density=108, quench=true,
   random=false, tags={"wet"}},
  {name="glass", type="solid", color=0xb8fcff, alpha=95, hit="shards", melt="liquid_glass"},
  {name="shards", type="powder", color=0x9de6e4, alpha=160, melt="liquid_glass"},
  {name="liquid_glass", type="liquid", color=0xffae54, density=170, random=false,
   lifetime=75, expire="glass", cool="glass", melt="liquid_glass"},
  {name="liquid_propane", type="liquid", color=0x98afff, density=58, random=false,
   lifetime=240, expire="propane", burn="fire", melt="propane"},
  {name="propane", type="gas", color=0xb1a3ef, alpha=100, burn="fire", cool="liquid_propane"},
}

for _, sample in ipairs(samples) do materials[#materials+1] = sample end

-- Flammable powders can share this stage and keep falling as they burn.
materials[#materials+1] = {name="burning_powder", type="powder", color=0xe87527,
                          hot=true, lifetime=120, expire="fire", tags={"scorching"}}

world.define_materials {
  materials=materials, prop="wood", flame="fire", vapor="smoke",
  tags={"wet", "scorching", "corrodible", "mortal"},
  players={{tags={"mortal"}}},
  reactions={
    {source="acid", target="#corrodible", other="air", one_in=3},
    {source="salt", target="water", self="air", other="brine"},
    {source="steel", target="water", self="rust", one_in=180},
    {source="steel", target="brine", self="rust", one_in=12},
    -- Sand passes through flames intact. Lava and the heat brush still melt it.
    {source="fire", target="sand", other="sand"},
  },
  contacts={
    {source="#scorching", player="mortal", effect="burn"},
    {source="#wet", player="mortal", effect="quench"},
    {source="acid", prop="corrodible", effect="erase", one_in=3},
  },
}
return samples

world.define_materials {
  prop="wood", flame="fire", vapor="smoke",
  tags={"wet","hot","player"}, players={{tags={"player"}}},
  contacts={
    {source="#wet", player="player", effect="quench"},
    {source="#hot", player="player", effect="burn"},
  },
  materials={
    {name="rock", type="solid", color=0x495573},
    {name="wood", type="solid", color=0xbb663e, float=true, burn="fire", one_in=24},
    {name="sand", type="powder", color=0xffbb4d},
    {name="water", type="liquid", color=0x118adc, alpha=175, quench=true, tags={"wet"}},
    {name="blood", type="liquid", color=0xba1236, alpha=218, quench=true, stain="K", edge="k", tags={"wet"}},
    {name="oil", type="liquid", color=0x78682b, density=80, burn="fuse"},
    {name="fuse", type="explosive", color=0xfff4ae},
    {name="ember", type="source", color=0xff7530, hot=true, tags={"hot"}},
    {name="smoke", type="gas", color=0xb4b2bf, alpha=110, lifetime=30, expire="air"},
    {name="fire", type="gas", color=0xff492e, hot=true, lifetime=60, expire="smoke", tags={"hot"}},
  },
}

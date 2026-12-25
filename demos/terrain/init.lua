world.define_materials {
  materials={
    {name="rock", type="solid", color=0x495573},
  },
}

game.name = "Terraces"
game.seed = 42

function game.on_world()
  world.map_generator {{kind="landscape", surface=576, amplitude=36, scale=80}}
end

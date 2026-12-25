world.define_materials {
  prop="wood",
  materials={
    {name="rock", type="solid", color=0x495573},
    {name="wood", type="solid", color=0xbb663e, float=true},
    {name="sand", type="powder", color=0xffbb4d},
  },
}

game.name = "Grove"
game.seed = 42

local sapling_id = 64
require("controls")(sapling_id)

local sapling
local ground = 507

function game.on_world(seed)
  game.rules_version = 'grove-2'
  world.layout = {initial = {0, 0, 832, 896}, delayed = {192, 384, 448, 192}}
  -- The hood and scarf pick up each player's suit color.
  local robe = texture.add("ranger", texture.rows({
    ".....J..g..",
    ".....g#g...",
    ".....###...",
    "....#SCC#..",
    "...#SCd###.",
    "...#Cd#YY#.",
    "...#dd####.",
    "gg..#ggJg#.",
    ".Jgg#SCd#..",
    "....#CCd#..",
    "...#SCddd#.",
    "...#######.",
  }, "."))
  texture.binding.robe = robe

  local tree = asset.image(texture.rows({
    "...g...",
    "..gJg..",
    ".Jgggg.",
    "..ggJ..",
    ".gJggg.",
    "gggggJg",
    "...b...",
    "...w...",
  }, "."))
  sapling = asset.prop {
    name = "sapling", image = tree, mask = tree, width = 21, height = 24,
    pivot = "bottom_center", anchor = "bottom", layer = "background",
  }
  tree:release()
  asset.bind_placement(sapling_id, sapling)
  local plant = require("terrain")(ground, asset.find_prop("sapling"))
  world.map_generator {
    {kind="fill", y=ground},
    {kind="lua", y=ground, height=1, generate=plant},
  }
end

function game.on_tick(tick)
  for _, p in ipairs(world.players()) do
    if p.input and (not p.x or p.input.op == "custom") then
      world.place_player(p.slot, 317, ground - 10)
    end
  end
  if tick == "1" then
    local blossom = asset.image("PLLY", 2, 2)
    game.state = world.spawn(sapling, 370, ground - 1, blossom)
    blossom:release()
    sapling:release()
    asset.unpublish("sapling")
  elseif tick == "600" then
    world.destroy(game.state)
    game.state = ''
  end
end

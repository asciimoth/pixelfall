game.name = "Grove"
game.seed = 42

local sapling_id = 64
require("controls")(sapling_id)

local sapling
local ground = 507

function game.on_world(seed)
  game.rules_version = 'grove-2'
  game.world_layout = {initial = {0, 0, 832, 896}, delayed = {192, 384, 448, 192}}
  -- The hood and scarf pick up each player's suit color.
  local robe = game.texture_add("ranger", game.texture_rows({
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
  game.texture_binding.robe = robe

  local tree = game.image(game.texture_rows({
    "...g...",
    "..gJg..",
    ".Jgggg.",
    "..ggJ..",
    ".gJggg.",
    "gggggJg",
    "...b...",
    "...w...",
  }, "."))
  sapling = game.prop {
    name = "sapling", image = tree, mask = tree, width = 21, height = 24,
    pivot = "bottom_center", anchor = "bottom", layer = "background",
  }
  tree:release()
  game.bind_placement(sapling_id, sapling)
  local plant = require("terrain")(ground, game.find_prop("sapling"))
  game.map_generator {
    {kind="fill", y=ground},
    {kind="lua", y=ground, height=1, generate=plant},
  }
end

function game.on_tick(tick)
  for _, p in ipairs(game.players()) do
    if p.input and (not p.x or p.input.op == "custom") then
      game.place_player(p.slot, 317, ground - 10)
    end
  end
  if tick == "1" then
    local blossom = game.image("PLLY", 2, 2)
    game.state = game.spawn(sapling, 370, ground - 1, blossom)
    blossom:release()
    sapling:release()
    game.unpublish("sapling")
  elseif tick == "600" then
    game.destroy(game.state)
    game.state = ''
  end
end

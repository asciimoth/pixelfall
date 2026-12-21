-- Run ./build/pixelfall demo/grove --solo and press Shift+Tab for Sapling.
game.name = "Grove"
game.seed = 42

local sapling
local ground = 507

function game.on_world(seed)
  game.rules_version('grove-2')
  game.world_layout({{320, ground - 5}}, {0, 0, 832, 896}, {192, 384, 448, 192})
  -- The hood and scarf pick up each player's suit color.
  local robe = table.concat({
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
  }):gsub("%.", "\0")
  game.bind_texture("robe", game.texture_add("ranger", robe, 11, 12))

  local pixels = table.concat({
    "...g...",
    "..gJg..",
    ".Jgggg.",
    "..ggJ..",
    ".gJggg.",
    "gggggJg",
    "...b...",
    "...w...",
  }):gsub("%.", "\0")
  local tree = game.image(pixels, 7, 8)
  sapling = game.prop {
    name = "sapling", image = tree, mask = tree, width = 21, height = 24,
    pivot = "bottom_center", anchor = "bottom", layer = "background",
  }
  tree:release()
  game.bind_tool("Sapling", sapling)
  game.map_generator("terrain", {
    config = { ground = ground },
    assets = { tree = sapling },
  })
end

function game.on_tick(tick)
  if tick == "1" then
    local blossom = game.image("PLLY", 2, 2)
    game.state(game.spawn(sapling, 370, ground - 1, blossom))
    blossom:release()
    sapling:release()
    game.unpublish("sapling")
  elseif tick == "600" then
    game.destroy(game.state())
    game.state('')
  end
end

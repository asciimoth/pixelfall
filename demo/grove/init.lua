-- Run ./build/pixelfall demo/grove --solo and press Shift+Tab for Sapling.
game.name = "Grove"
game.seed = 42

-- Reuse the parent demo's local interface with a different palette.
package.path = package.path .. ";../?.lua"
game.margins(20, 28)
local tools = require("tools")
for i = #tools, 1, -1 do
  if tools[i].first then table.remove(tools, i) end
end
tools[#tools + 1] = {name="Sapling", first=64, count=1, bottom=true, color=0x89df91}
require("hud")

local sapling
local ground = 507

function game.on_world(seed)
  game.rules_version('grove-2')
  game.world_layout({{320, ground - 5}}, {0, 0, 832, 896}, {192, 384, 448, 192})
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
  game.bind_texture("robe", robe)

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
  game.bind_placement(64, sapling)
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

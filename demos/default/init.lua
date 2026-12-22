game.name = "Pixelfall"
game.seed = 57017
game.margins(20, 28)
require("hud")

game.log("info", "Loaded")

function game.on_role(role)
  if role == "host" then
    require("assets")
  end
  game.log("info", "Role:", role)
  game.title = game.name .. " (" .. role .. ")"
end

function game.on_world(seed)
  game.presentation {
    spray_width = 13, spray_height = 11,
    parallax_x = 4, parallax_y = 2, flash_hold = 2,
  }
  local art = game.seed_word(seed, 4)
  require("assets.procedural")(game.seed_word(art, 0))
  require("assets.flash")(game.seed_word(art, 1))

  local layout = require("map.layout")
  local spawn_y = layout.surface + 118
  game.world_layout({
    {306, spawn_y}, {334, spawn_y}, {320, spawn_y}, {292, spawn_y}, {348, spawn_y},
  }, {0, 0, 832, 896}, {192, layout.surface, 448, 192})
  local props = require("props")
  require("tools").bind(props)

  local exports = {
    house = "house",
    boat8 = props.boat[8], boat16 = props.boat[16],
    barrel4 = props.barrel[4], barrel8 = props.barrel[8],
    backbarrel = props.background.barrel[8], backbox = props.background.box[10],
  }
  for size = 4, 10 do exports["fir" .. size] = props.fir[size] end
  game.map_generator("map.terrain", {
    config = layout,
    assets = exports,
    groups = {{ x = -1536, y = 320, columns = 10, rows = 5 }},
  })
end

function game.on_window()
  game.log("info", "Window inited")
end

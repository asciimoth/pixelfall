game.name = "Pixelfall"
game.seed = 57017
game.margins(20, 28)
local damage = require("damage")
require("hud")

game.log("info", "Loaded")

function game.on_role(role)
  if role == "host" then
    require("assets")
  else
    game.on_view = damage.sync
  end
  game.log("info", "Role:", role)
  game.title = game.name .. " (" .. role .. ")"
end

function game.on_world(seed)
  damage.setup(seed)
  game.presentation {
    spray_width = 13, spray_height = 11,
    parallax_x = 4, parallax_y = 2, flash_hold = 2,
  }
  local art = game.seed_word(seed, 4)
  require("assets.procedural")(game.seed_word(art, 0))
  require("assets.flash")(game.seed_word(art, 1))

  local layout = require("map.layout")
  game.world_layout({0, 0, 832, 896}, {192, layout.surface, 448, 192})

  -- Place a character on first input. R takes it back to the tank.
  local start_x = {303, 331, 317, 289, 345}
  function game.on_tick()
    damage.sync()
    for _, p in ipairs(game.players()) do
      if p.input and (not p.x or p.input.op == "custom") then
        local x, y = start_x[p.slot + 1], layout.surface + 113
        -- Look above any new obstruction in the tank.
        for top = y, y - 64, -1 do
          if game.player_fits(x, top) then
            game.place_player(p.slot, x, top)
            break
          end
        end
      end
    end
  end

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

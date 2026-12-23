game.name = "Pixelfall"
game.seed = 57017
game.margin_top = 20
game.margin_bottom = 28
local damage = require("damage")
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
  damage.setup(seed)
  game.presentation = {
    spray_width = 13, spray_height = 11,
    parallax_x = 4, parallax_y = 2, flash_hold = 2,
  }
  local art = game.seed_word(seed, 4)
  require("assets.procedural")(game.seed_word(art, 0))
  require("assets.flash")(game.seed_word(art, 1))

  local layout = require("map.layout")
  game.world_layout = {initial = {0, 0, 832, 896}, delayed = {192, layout.surface, 448, 192}}

  -- Place a character on first input. R takes it back to the tank.
  local start_x = {303, 331, 317, 289, 345}
  local function spawn(slot, respawning)
    local x, y = start_x[slot + 1], layout.surface + 113
    -- Respawning can use the open air above a blocked tank.
    local min_y = respawning and layout.surface - 64 or y - 64
    for top = y, min_y, -1 do
      local fits = game.player_fits(x, top)
      if fits then
        game.place_player(slot, x, top)
        return true
      elseif fits == nil then
        for _, left in ipairs({x, x + 5}) do
          game.chunk_request(left, top)
          game.chunk_request(left, top + 9)
        end
      end
    end
  end
  function game.on_tick()
    damage.tick(spawn)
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

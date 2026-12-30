require("materials")
game.name = "Pixelfall"
game.seed = 57017
window.margin_top = 20
window.margin_bottom = 28
local damage = require("damage")
require("hud")

game.log("info", "Loaded")

function game.on_role(role)
  if role == "host" then
    require("assets")
  end
  game.log("info", "Role:", role)
  window.title = game.name .. " (" .. role .. ")"
end

function game.on_world(seed)
  damage.setup(seed)
  asset.presentation = {
    spray_width = 13, spray_height = 11,
    parallax_x = 4, parallax_y = 2, flash_hold = 2,
  }
  local art = rng.seed_word(seed, 4)
  require("assets.procedural").setup(rng.seed_word(art, 0))
  require("assets.flash")(rng.seed_word(art, 1))

  local layout = require("map.layout")
  world.layout = {initial = {0, 0, 832, 896}, delayed = {192, layout.surface, 448, 192}}

  -- Place a character on first input. R takes it back to the tank.
  local start_x = {303, 331, 317, 289, 345}
  local function spawn(slot, respawning)
    local x, y = start_x[slot + 1], layout.surface + 113
    -- Respawning can use the open air above a blocked tank.
    local min_y = respawning and layout.surface - 64 or y - 64
    for top = y, min_y, -1 do
      local fits = world.player_fits(x, top)
      if fits then
        world.place_player(slot, x, top)
        return true
      elseif fits == nil then
        for _, left in ipairs({x, x + 5}) do
          world.chunk_request(left, top)
          world.chunk_request(left, top + 9)
        end
      end
    end
  end
  local props = require("props")
  function game.on_tick(tick)
    if tick == "1" then
      local sample = props.bottle_water[6]
      world.spawn(sample, 392, layout.surface + 225)
      world.spawn(sample, 481, layout.surface + 225)
    end
    damage.tick(spawn)
  end

  require("tools").bind(props)

  require("map.terrain")(layout, props)
end

function window.on_open()
  game.log("info", "Window inited")
end

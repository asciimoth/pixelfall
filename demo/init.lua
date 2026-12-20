game.name = "Pixelfall"
game.seed = 57017

game.log("info", "Loaded")

function game.on_role(role)
  if role == "host" then
    require("assets")
  end
  game.log("info", "Role:", role)
  game.title = game.name .. " (" .. role .. ")"
end

function game.on_world(seed)
  local art = game.seed_word(seed, 4)
  require("assets.procedural")(game.seed_word(art, 0))
  require("assets.flash")(game.seed_word(art, 1))
end

function game.on_window()
  game.log("info", "Window inited")
end

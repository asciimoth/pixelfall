game.name = "Pixelfall"
game.seed = 57017

game.log("info", "Loaded")

function game.on_role(role)
  game.log("info", "Role:", role)
  game.title = game.name .. " (" .. role .. ")"
end

function game.on_window()
  game.log("info", "Window inited")
end

game.name = "Pixelfall"
game.seed = 57017

game.log("info", "Loaded")

function game.on_role(role)
    game.title = game.name .. " (" .. role .. ")"
end

game.name = "Pixelfall"
game.seed = 57017

game.log("info", "Loaded")

function game.on_role(role)
    function game.on_window()
        game.title = game.name .. " (" .. role .. ")"
    end
end

local assets = {}
for _, name in ipairs({"barrel", "fir", "bomb", "arrow", "house", "spray", "robe"}) do
  assets[name] = game.image_load("assets/" .. name .. ".png", name, true)
end

game.texture_binding.spray = assets.spray
game.texture_binding.robe = assets.robe
return assets

local assets = {}
for _, name in ipairs({"barrel", "fir", "bomb", "arrow", "house", "spray", "robe"}) do
  assets[name] = game.image_load("assets/" .. name .. ".png", name, true)
end

game.bind_texture("spray", assets.spray)
game.bind_texture("robe", assets.robe)
return assets

local assets = {}
for _, name in ipairs({"barrel", "fir", "bomb", "arrow", "spray", "robe"}) do
  assets[name] = asset.image_load("assets/" .. name .. ".png", name, true)
end

texture.binding.spray = assets.spray
texture.binding.robe = assets.robe
return assets

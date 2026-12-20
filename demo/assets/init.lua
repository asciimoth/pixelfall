-- These slots are shared by the simulation, previews and streamed views.
local function load(id, name)
  game.texture_load(name, "assets/" .. name .. ".png", id)
end

load(2, "barrel")
load(3, "fir")
load(4, "bomb")
load(5, "arrow")
load(6, "house")
load(7, "spray")
load(26, "robe")

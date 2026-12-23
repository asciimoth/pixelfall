game.name = "Generator"
local east = {x=896,y=0,columns=2,rows=2}
local west = {x=-128,y=-64,columns=2,rows=2}
local function bad(t) assert(not pcall(game.map_generator,'map',{groups=t})) end
bad({east,east}) bad({[2]=east}) bad({x=east})
bad({{x=1,y=0,columns=1,rows=1}})
bad({{x=0,y=0,columns=1,rows=33554432}})
bad({{x=2147483584,y=0,columns=2,rows=1}})
assert(not pcall(game.map_generator,'map',{assets={im='missing'}}))
game.texture_add('trim','wJ',2,1)
local groups = {east, west}
for i=3,128 do groups[i]={x=i*64,y=-640,columns=1,rows=1} end
groups[129] = east
bad(groups)
groups[129] = {x=1280,y=0,columns=1,rows=1025}
game.map_generator("map", {assets={stripe='trim'}, groups=groups})

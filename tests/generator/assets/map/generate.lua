assert(... == "map.generate")
local shared = require("shared")
local paint = require("map.terrain")
assert(paint == require("map.terrain"))
return function(moss, tree)
  local previous
  return function(c, x, y, seed)
    assert(shared.host and shared == require("shared") and game.canvas_load)
    shared.generated = true
    if previous then assert(not pcall(previous.material,previous,0,0)) end
    previous = c
    assert(type(seed) == "string" and moss:pixels() == "wJgg")
    assert(not pcall(c.fill,c,"wood",63,63,2,1))
    assert(not pcall(c.spawn,c,moss,0,0))
    assert(not pcall(game.map_generator, {}))
    paint(c, moss)
    local ice = game.image(game.random_grid(seed,0,0,4,2,"C"),4,2)
    local icicle = game.prop{image=ice,mask=ice}
    if x==-24*64 and y==5*64 then
      local large = game.image(("\0"):rep(257*256-1) .. "C",257,256)
      c:stamp(large,-256,41-255)
      for i=1,257 do c:spawn(icicle,2,2) end
    elseif x==0 and y==0 then
      assert(not pcall(c.spawn, c, tree, 0, 0, "missing"))
      assert(not pcall(c.fill, c, "rock\0", 0, 0, 1, 1))
      assert(c:material(0, 0) == "air")
      c:spawn(tree,32,20,ice)
      c:spawn(icicle,32,20)
      c:spawn(icicle,8,20)
    elseif x==896 and y==0 then
      c:spawn(icicle,63,16)
    end
    icicle:release()
    ice:release()
  end
end

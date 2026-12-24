assert(... == "map.generate")
local shared = require("shared")
local paint = require("map.terrain")
assert(paint == require("map.terrain"))
return function(config)
  local leaf = config.depth
  for i = 1, 1024 do leaf = leaf[1] end
  assert(leaf == config.child)
  leaf = leaf[1]
  assert(type(leaf) == "table" and not next(leaf))
  assert(not private and not io and not loadfile and not package)
  assert(not game.canvas_load and not game.layout)
  local tile = game.canvas(8, 8)
  tile:text(0, 0, "A", game.texture_color(string.byte("C")))
  assert(tile:indexed():sub(2, 2) == "C")
  assert(not pcall(require, "ffi"))
  assert(not pcall(require, "package"))
  assert(not pcall(require, "jit.util"))
  assert(not pcall(require, "../shared"))
  assert(not pcall(require, "map..terrain"))
  assert(not shared.host)
  assert(config.seed == game.seed_word("18446744073709551615", 3))
  assert(config.a == config.b and config.a[1] == -3.5 and config.a[2] == false)
  assert(config[true]["a\0b"] == "x\0y" and config[-0.5] == "")
  config.a[1] = 88
  local previous
  return function(c, x, y, seed)
    if previous then assert(not pcall(previous.pixels,previous,'moss')) end
    previous = c
    assert(type(seed) == 'string' and not game.texture_remove)
    assert(not pcall(c.fill,c,'wood',63,63,2,1))
    assert(not pcall(c.image,c,'moss','P',1,1))
    assert(not pcall(c.image,c,'bad','?',1,1))
    c:image('bad','C',1,1)
    assert(not pcall(c.spawn,c,'moss',0,0))
    local pixels,w,h=c:pixels('moss')
    assert(pixels=='wJgg' and w==4 and h==1)
    paint(c)
    c:image('ice', game.random_grid(seed,0,0,4,2,'C'),4,2)
    c:prop{name='icicle',image='ice',mask='ice'}
    if x==-24*64 and y==5*64 then
      local large = ('\0'):rep(257*256-1) .. 'C'
      c:image('large',large,257,256)
      assert(c:pixels('large') == large)
      c:stamp('large',-256,41-255)
      for i=1,257 do c:spawn('icicle',2,2) end
    elseif x==0 and y==0 then
      assert(not pcall(c.pixels, c, 'tree'))
      assert(not pcall(c.prop, c, {name='leaf', image='missing'}))
      c:prop{name='leaf', image='moss'}
      assert(not pcall(c.spawn, c, 'leaf', 0, 0, 'missing'))
      assert(not pcall(c.fill, c, 'rock\0', 0, 0, 1, 1))
      assert(c:material(0, 0) == 'air')
      assert(c:pixels(('alias'):rep(20) .. 256) == 'wJgg')
      local prefix = ('local'):rep(20)
      for i=1,128 do c:image(prefix .. i,'C',1,1) end
      assert(c:pixels(prefix .. 128)=='C')
      assert(not pcall(c.image,c,prefix .. 1,'C',1,1))
      c:spawn('tree',32,20,'ice')
      c:spawn('icicle',32,20)
      c:spawn('icicle',8,20)
    elseif x==896 and y==0 then
      c:spawn('icicle',63,16)
    end
  end
end

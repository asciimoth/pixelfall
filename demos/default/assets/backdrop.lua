-- Cache a seed preview until the next committed edit or host update.
local procedural = require("assets.procedural")
local side, floor = procedural.side, math.floor
local sky, seed
local function preview(value)
  local art = rng.seed_word(rng.seed_word(value, 4), 0)
  local tile = procedural.sky(art)
  sky = canvas.new(720, 432, 0xffac81)
  local function gradient(top, height, a, b)
    local strip = canvas.new(1, height)
    strip:gradient(a, b)
    sky:blit(strip:resize(720, height), 0, top)
  end
  gradient(0, 72, 0x090d23, 0x111832)
  gradient(72, 135, 0x111832, 0x674f7a)
  gradient(207, 75, 0x674f7a, 0xffac81)
  for y=0,431,side do
    for x=0,719,side do
      sky:blit(canvas.indexed(tile(360+x, y-72), side, side), x, y)
    end
  end
  seed = value
end

-- A pair of the map's grassy rock shelves frame the wider views.
local function island(width, tree, slot)
  local out = canvas.new(width, 132)
  out:blit(canvas.load("assets/fir.png"), tree, 4)
  out:blit(require("lobby").robe(slot), width-25, 58)
  for x=0,width-1 do
    local depth = 6 + floor((width-x)/2) + rng.random_int(slot, floor(x/6), 12)
    out:rect(x, 70, 1, depth, 0x283450)
    for y=0,depth-2 do
      if (x+floor(y/4)*4)%8 ~= 0 and y%4 ~= 3 then out:point(x, 70+y, 0x495573) end
    end
    out:rect(x, 70, 1, 2+rng.random_int(slot, x, 4), 0x297965)
    out:point(x, 70, 0x75e896)
  end
  return out
end

local left, right = island(84, 12, 0), island(96, 18, 1):transform("flip_x")
local title = canvas.new(57, 10)
title:text(1, 2, "PIXEL", 0x324363)
title:text(33, 2, "FALL", 0x246275)
title:text(1, 1, "PIXEL", 0xeaf1ff)
title:text(33, 1, "FALL", 0x72ffdf)
title:outline(0x0e1425)

return function(f, ui, value, top)
  if value ~= seed then preview(value) end
  local scale = math.max(f.width/720, f.height/432)
  local w, h = math.ceil(720*scale), math.ceil(432*scale)
  ui.image(floor((f.width-w)/2), floor((f.height-h)/2), sky, w, h)
  if f.width >= 568 then
    ui.image(0, f.height-158, left)
    ui.image(f.width-96, f.height-186, right)
  end
  local size = math.min(5, floor(top/12))
  if size >= 2 then
    ui.image(floor((f.width-57*size)/2), top-12*size, title, 57*size, 10*size)
  end
end

-- Stamp the incline and the winding passage as one cut. Every chunk sees
-- the same outline, even where the cave noise would close the way down.
local function passage()
  local c = canvas.new(448, 992)
  local function cut(x, y, radius)
    c:circle(x+1152, y-576, radius, 0xffffff)
  end
  local path = {
    {-772,632,26}, {-900,760,26}, {-956,790,32}, {-968,864,17}, {-920,922,34},
    {-997,980,19}, {-1012,1072,26}, {-1084,1120,17}, {-1080,1194,34},
    {-986,1250,20}, {-1016,1330,25}, {-940,1392,17}, {-940,1516,30},
  }
  for i = 2, #path do
    local a, b = path[i-1], path[i]
    for j = 0, 32 do
      local function sample(k)
        return a[k] + math.floor((b[k]-a[k])*j/32)
      end
      cut(sample(1), sample(2), sample(3))
    end
  end
  cut(-886, 929, 15) -- Open the side gallery above the first pond.
  return asset.image(c:indexed())
end

-- A braced timber canopy, a hanging pit lamp and sleepers on the way down.
-- The short right support leaves a walk-in opening from the forest.
local function headframe()
  local c = canvas.new(192, 256)
  local dark, wood, edge = 0x46283c, 0x824038, 0xc36a40
  local function beam(x, y, w, h)
    c:rect(x, y, w, h, dark)
    c:rect(x+1, y+1, w-2, h-2, wood)
    if h > w then c:rect(x+1, y+1, 2, h-2, edge)
    else c:rect(x+1, y+1, w-2, 2, edge) end
  end
  for i = 0, 5 do c:line(30, 215+i, 149, 96+i, i == 0 and edge or dark) end
  for i = 0, 14 do beam(141-8*i, 96+8*i, 10, 6) end
  -- Follow the roof of the cut with a second stringer and pit lamps.
  for i = 0, 4 do c:line(12, 163+i, 78, 97+i, i == 4 and edge or wood) end
  local function lamp(x, y)
    c:line(x, y, x, y+9, dark)
    c:rect(x-4, y+9, 9, 13, dark)
    c:rect(x-3, y+11, 7, 9, 0xffb338)
    c:rect(x-1, y+12, 3, 7, 0xfff6b0)
  end
  lamp(30, 146)
  lamp(62, 114)
  for _, side in ipairs({-1, 1}) do
    local post = 124 + side*43
    beam(post-4, 39, 9, side < 0 and 61 or 31)
    for i = 0, 4 do
      c:line(post, 68-i, post-side*24, 44-i, i == 4 and edge or wood)
      c:line(124, 9+i, 124+side*57, 37+i, i == 0 and edge or wood)
    end
    beam(post-6, 64, 13, 5)
    c:rect(post-1, 65, 2, 2, 0xadb6cc)
  end
  beam(120, 14, 9, 26)
  beam(67, 36, 115, 9)
  beam(101, 23, 47, 16)
  c:text(110, 28, "MINES", 0xffdf96)
  lamp(124, 45)
  return asset.image(c:indexed())
end

return function(layers)
  layers[#layers+1] = {kind="image", x=-1152, y=576, material="air", source=passage()}
  layers[#layers+1] = {kind="image", x=-896, y=544, material="wood", source=headframe()}
end

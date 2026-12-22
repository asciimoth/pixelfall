-- The opening sketch uses the same editable shapes as a mouse drag.
local shapes = {}
local function line(x, y, x2, y2, ink)
  shapes[#shapes+1] = {tool=1, ink=ink, x=x, y=y, dx=x2-x, dy=y2-y}
end

local function ring(x, y, radius, ink)
  shapes[#shapes+1] = {tool=3, ink=ink, x=x, y=y, dx=radius, dy=0}
end

-- Frame, mountains and snowcaps.
shapes[1] = {tool=2, ink=1, x=-180, y=-124, dx=360, dy=246}
line(-180, 38, -94, -48, 1)
line(-94, -48, -2, 44, 1)
line(-38, 8, 44, -74, 1)
line(44, -74, 136, 18, 1)
line(110, -8, 134, -32, 1)
line(134, -32, 180, 14, 1)
line(-112, -30, -94, -20, 1)
line(-94, -20, -76, -30, 1)
line(22, -52, 44, -40, 1)
line(44, -40, 66, -52, 1)
line(-180, 64, 180, 64, 1)

-- Sun, reflections and stars.
ring(-29, -54, 21, 2)
ring(-29, -54, 27, 2)
line(-29, -94, -29, -88, 2)
line(-29, -21, -29, -15, 2)
line(-69, -54, -63, -54, 2)
line(5, -54, 11, -54, 2)
line(-42, 74, -10, 74, 3)
line(-56, 83, 4, 83, 3)
line(-44, 92, -15, 92, 3)
line(-38, 101, -18, 101, 3)
line(95, 76, 151, 76, 4)
line(-154, 92, -122, 92, 4)
ring(147, -89, 3, 4)
ring(-155, -9, 3, 4)
ring(62, 26, 3, 4)
line(-159, -73, -141, -73, 4)
line(-150, -82, -150, -64, 4)
line(90, -82, 100, -82, 4)
line(95, -87, 95, -77, 4)
return shapes

local assets = require("assets")
local floor = math.floor
local props = {beam = {}, box = {}, boat = {}, barrel = {}, fir = {},
               background = {box = {}, barrel = {}}}

-- Author the physical silhouette independently of the surface art.
local function silhouette(width, height, inset)
  local rows = {}
  for y = 0, height - 1 do
    local gap = inset(y)
    local empty = ("\0"):rep(gap)
    rows[y + 1] = empty .. ("w"):rep(width - 2 * gap) .. empty
  end
  return asset.image(table.concat(rows), width, height)
end

local function plank(width, height, mask)
  return {tags={"corrodible"}, width = width, height = height, mask = mask, image = assets.grain, sample = "tile"}
end

for size = 1, 16 do
  props.beam[size] = asset.prop(plank(8 * size, size))
  local box = plank(size, size)
  props.box[size] = asset.prop(box)
  box.layer = "background"
  props.background.box[size] = asset.prop(box)

  local rim = floor((size + 1) / 2)
  local edge = ("w"):rep(rim)
  local sides = edge .. ("\0"):rep(8 * size - 2 * rim) .. edge
  local hull = sides:rep(rim) .. ("w"):rep(8 * size * rim)
  local mask = asset.image(hull, 8 * size, 2 * rim)
  props.boat[size] = asset.prop(plank(8 * size, 2 * rim, mask))
  mask:release()

  local width, height = 6 + rim, 8 + floor(size / 2)
  mask = silhouette(width, height, function(y)
    local distance = math.min(y, height - 1 - y)
    if distance == 0 and height >= 11 then return 2 end
    if distance < floor(height / 3) then return 1 end
    return 0
  end)
  local barrel = {tags={"corrodible"}, image = assets.barrel, mask = mask, liquid = "random", fill = 10}
  props.barrel[size] = asset.prop(barrel)
  barrel.layer = "background"
  props.background.barrel[size] = asset.prop(barrel)
  mask:release()

  props.fir[size] = asset.prop {
    image = assets.fir, mask = assets.fir, layer = "background",
    width = 15 + 2 * floor(size / 3), height = 32 + 3 * size,
    pivot = "bottom_center", anchor = "bottom",
  }
end

props.bomb = asset.prop {
  image = assets.bomb, mask = assets.bomb, width = 11, height = 11,
  material = "rock", collider = "circle", resistant = true, spin = true, fuse = 180,
  radius = 28, reach = 80,
}

for _, burning in ipairs({false, true}) do
  asset.bind_projectile(asset.prop {
    image = assets.arrow, mask = assets.arrow, width = 9, height = 3,
    layer = "background", speed = 12, attach = true, burning = burning,
  })
end

local caps = asset.image(texture.rows({
  "....YYYY.....",
  "...Yahaaa....",
  "..aahaaYao...",
  ".aYaaaaooo...",
  ".oRoRRoRoR...",
  "....stp......",
  "....stp...hh.",
  ".hh..tp..aYao",
  "aYao.tp..RRRR",
  "RRRR.st...tp.",
  "..pt.stp.pt..",
  "...pstsppp...",
}, "."))
props.mushrooms = asset.prop {
  image=caps, mask=caps, material="wood", layer="background",
  pivot="bottom_center", anchor="bottom",
}

return props

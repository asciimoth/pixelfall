local assets = require("assets")
local floor = math.floor
local props = {beam = {}, box = {}, boat = {}, barrel = {}, fir = {}, stone = {}, ice = {},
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
  return {width = width, height = height, mask = mask, image = assets.grain, sample = "tile"}
end

-- Sample cell centers so the painted rim matches the rolling collider.
local function stone(radius)
  local pixels = {}
  for row = 0, 2 * radius - 1 do
    for col = 0, 2 * radius - 1 do
      local x, y = col + 0.5 - radius, row + 0.5 - radius
      local d = x*x + y*y
      local ink = "\0"
      if d <= radius*radius then
        local light = x + y + d / radius
        local fleck = (col*17 + row*31 + col*row) % 23
        if d > (radius-1)^2 then ink = light < 0 and "l" or "#"
        elseif light < 0 then ink = fleck < 3 and "S" or "l"
        elseif light < radius then ink = fleck < 4 and "D" or "m"
        else ink = fleck < 3 and "m" or "d" end
      end
      pixels[#pixels+1] = ink
    end
  end
  local image = asset.image(table.concat(pixels), 2 * radius, 2 * radius)
  local prop = asset.prop {image=image, mask=image, material="rock", collider="circle"}
  image:release()
  return prop
end

for size = 1, 16 do
  props.stone[size] = stone(size + 2)
  local side = 2 * (size + 2)
  props.ice[size] = asset.prop {width=side, height=side, material="ice"}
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
  local barrel = {image = assets.barrel, mask = mask, liquid = "random", fill = 10}
  props.barrel[size] = asset.prop(barrel)
  barrel.layer = "background"
  props.background.barrel[size] = asset.prop(barrel)
  mask:release()

  props.fir[size] = asset.prop {
    image = assets.fir, mask = assets.fir, layer = "background",
    width = 15 + 2 * floor(size / 3), height = 32 + 3 * size,
    pivot = "bottom_center", anchor = "bottom",
    collide_while_anchored = false,
  }
end

local bottle_rows = {
  "...SSMMM...",
  "...lMMDD...",
  "...MS lM...",
  "...MS lM...",
  "...MS lM...",
  "..MS   lM..",
  ".MS     lM.",
  "MS       lM",
  "MS       lM",
  "MS       lM",
  "MS       lM",
  "Ml       lM",
  "Ml       lM",
  "MS       lM",
  "MS       lM",
  "MS       lM",
  "Ml       lM",
  "Ml       lM",
  "MS       lM",
  ".MSSllMMMD.",
  "..MMMMMMM..",
}
-- Spaces mark the enclosed cavity. Dots mark the air outside the bottle.
local marked, base_width, base_height = texture.rows(bottle_rows, ".")
local pixels = marked:gsub(" ", "\0")
local bottle = asset.image(pixels, base_width, base_height)
local liquids = {"water", "oil", "wine", "acid", "molten_potassium_salt"}
for _, liquid in ipairs(liquids) do props["bottle_" .. liquid] = {} end

-- Keep the cavity growing at each step after nearest-neighbor sampling.
local widths = {5, 6, 7, 9, 10, 11, 12, 13, 15, 16, 17, 18, 19, 21, 22}
for size, width in ipairs(widths) do
  local height = floor(base_height * width / base_width + 0.5)
  local scaled = texture.resize(marked, base_width, base_height, width, height)
  local _, capacity = scaled:gsub(" ", "")
  for _, liquid in ipairs(liquids) do
    props["bottle_" .. liquid][size] = asset.prop {
      image = bottle, mask = bottle, width = width, height = height,
      material = "glass", pivot = "bottom_center",
      liquid = liquid, volume = floor(2 * capacity / 3), cavity = true,
    }
  end
end
bottle:release()

local rows = {
  "hGGGGGGh................................",
  "WaaaaaaGld..............................",
  "......dSSld.............................",
  ".......dSlm.............................",
  ".......dSlm.............................",
  ".......dSMD..........................SSl",
  ".......dlMD..........................lMD",
  ".......dlMD..........................lMD",
  ".......dMSm..........................SSD",
  ".......dSSl..........................SlD",
  ".......dlMD..........................lMD",
  ".......dMmD..........................MmD",
  ".......dMmD..........................MmD",
  ".......dSlSSSSSllSSSSSSSSSSSlllSSSSSSSlD",
  ".......dMSlMMMlSlMMMMllllMMlSSlMMllllMMD",
  ".......d#lDGGDDGGDDGGDDGGDDGGDDGGDDGDl#D",
  ".......d#DGGDDGGDDGGDDGGDDGGDDGGDDGGDD#D",
  ".......dDDdddddddddddddddddddddddddddDDd",
  "..........DmllD................DmllD....",
  ".........ml###mD..............ml###mD...",
  ".........m#lSl#m..............m#lSl#m...",
  ".........d#lMl#d..............d#lMl#d...",
  ".........d#mlm#d..............d#mlm#d...",
  ".........#d###d#..............#d###d#...",
  "..........#####................#####....",
}
-- Leave room for the uprights to flare out without moving the placement pivot.
for i, row in ipairs(rows) do rows[i] = "....." .. row .. "....." end
local pixels, width, height = texture.rows(rows, ".")
local trolley = asset.image(pixels, width, height, "trolley", true)
props.trolley = asset.prop {
  image=trolley, mask=trolley, material="steel", roller_diameter=7,
}

props.bomb = asset.prop {
  image = assets.bomb, mask = assets.bomb, width = 11, height = 11,
  material = "rock", collider = "circle", resistant = true, spin = true, fuse = 180,
  radius = 28, reach = 80,
  cut = {radius=48, shards=4, fallback="rock"},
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

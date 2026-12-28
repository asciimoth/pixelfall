-- The custom tap is recorded with the player's frame. Values 1..16 are
-- reserved for returning home. Each cutter gets 16 sizes per shape.
local cut = {
  {name="CUT OUT", color=0x7ce7d6},
  {name="CRACK 4", color=0xffcc72, shards=4},
  {name="CRACK 16", color=0xff9155, shards=16},
  {name="ROCK CUT", color=0xc0cce0, filter="rock"},
  {name="ICE CUT", color=0x65c5ff, filter="#frozen"},
  {name="SOIL CAST", color=0xeea16a, fallback="rock"},
  {name="CUT CLEAR", color=0xff83c5, delete="all"},
}

for i, tool in ipairs(cut) do
  tool.op, tool.cut = "custom", i
end

cut.screen = {name="SCREEN CRACK", color=0xff9155, screen_cut=true}
local screen_topic = "screen_cut"
local coord_min, coord_max = -2^31, 2^31-1

function cut.press_screen(e)
  local x, y = math.max(coord_min, e.left), math.max(coord_min, e.world_top)
  local right = math.min(coord_max, e.left + e.width - 1)
  local bottom = math.min(coord_max, e.world_top + e.height - 1)
  if x <= right and y <= bottom then
    net.send_host(screen_topic, {x=x, y=y, width=right-x+1, height=bottom-y+1})
  end
end

local function integer(n, low, high)
  return type(n) == "number" and n >= low and n <= high and n == math.floor(n)
end

function cut.setup_screen(can_cut)
  net.on_message[screen_topic] = function(slot, area)
    if type(area) ~= "table" then return end
    local x, y, width, height = area.x, area.y, area.width, area.height
    -- Bound requests by the maximum render crop, including the viewport guard.
    if not integer(width, 1, 896) or not integer(height, 1, 640)
       or not integer(x, coord_min, coord_max - width + 1)
       or not integer(y, coord_min, coord_max - height + 1) then return end
    local player = world.player[slot]
    if player and player.x and can_cut(slot) then
      world.cut_into_prop(x, y, width, height, {shards=16})
    end
  end
end

function cut.encode(tool, size, square)
  return 16 + (tool.cut - 1) * 32 + (square and 16 or 0) + size
end

-- The smallest disk needs a usable interior after the one-cell rim is removed.
function cut.radius(size)
  return math.max(3, 2 * size)
end

function cut.decode(value)
  local n = value - 17
  return cut[1 + math.floor(n / 32)], cut.radius(n % 16 + 1), n % 32 >= 16
end

local disks = {}
local function disk(r)
  if not disks[r] then
    local rows = {}
    for y = -r, r do
      local half = math.floor(math.sqrt(r*r - y*y))
      local pad = string.rep("\0", r - half)
      rows[#rows+1] = pad .. string.rep("\1", 2*half + 1) .. pad
    end
    disks[r] = table.concat(rows)
  end
  return disks[r]
end

function cut.apply(input)
  local tool, r, square = cut.decode(input.radius)
  if not tool then return end
  -- Clip at the signed coordinate limits before building the command.
  local x, y = input.x, input.y
  local left, top = math.max(-2^31, x-r), math.max(-2^31, y-r)
  local right, bottom = math.min(2^31-1, x+r), math.min(2^31-1, y+r)
  local options = {filter=tool.filter, shards=tool.shards, fallback=tool.fallback,
                   delete=tool.delete}
  if not square then
    local mask = disk(r)
    if right-left < 2*r or bottom-top < 2*r then
      local rows = {}
      for row = top, bottom do
        local start = (row-y+r)*(2*r+1) + left-x+r + 1
        rows[#rows+1] = mask:sub(start, start+right-left)
      end
      mask = table.concat(rows)
    end
    options.mask = mask
  end
  world.cut_into_prop(left, top, right-left+1, bottom-top+1, options)
end

return cut

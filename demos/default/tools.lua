-- Placement IDs are shared by both roles. Only the host constructs the props.
local wood = 0xffbd76
local box = {name="BOX", source="box", color=wood, first=80, count=16, background=true}
local grab = {name="GRAB", color=0x7ce7d6, op="grab"}
local tools = {
  {name="SAND", color=0xffcc72, material="sand"},
  {name="WATER", color=0x61d4ff, material="water"},
  {name="ROCK", color=0xc0cce0, material="rock"},
  {name="WOOD", color=0xeea16a, material="wood"},
  {name="FIRE", color=0xff8264, op="ignite"},
  {name="OIL", color=0xd6cf69, material="oil"},
  {name="BEAM", source="beam", color=wood, first=64, count=16, background=true, alternate=box},
  grab,
  {name="BOAT", source="boat", color=wood, first=96, count=16, background=true},
  box,
  {name="BARREL", source="barrel", color=wood, first=112, count=16, background=true},
  {name="SPRAY", color=0xff83c5, op="spray"},
  {name="PAINT", color=0x38f5eb, op="paint"},
  {name="BLOOD", color=0xf34a61, material="blood"},
  {name="FIR", source="fir", color=0x89df91, first=128, count=16, bottom=true},
  {name="BOMB", source="bomb", color=0xff9155, first=144, count=1, background=true},
  {name="STONE", source="stone", color=0xc0cce0, first=145, count=16, background=true},
  {name="TROLLEY", source="trolley", color=0xacdeff, first=161, count=1, background=true},
  {name="ICE CUBE", source="ice", color=0x65c5ff, first=162, count=16, background=true,
   new_page=true},
}
tools[#tools+1] = {name="HEAT", op="heat", color=0xff924b}
tools[#tools+1] = {name="COOL", op="cool", color=0x73ecff}
tools.mix = {name="MIX", op="mix", color=0xd4a2ff}
tools[#tools+1] = tools.mix
local bottle_count = 15
for i, bottle in ipairs({
  {name="WATER BOTTLE", source="bottle_water", color=0xb8fcff},
  {name="OIL BOTTLE", source="bottle_oil", color=0xd6cf69},
  {name="WINE BOTTLE", source="bottle_wine", color=0x9f3474},
  {name="ACID BOTTLE", source="bottle_acid", color=0xa9ee40},
  {name="POTASSIUM SALT BOTTLE", source="bottle_molten_potassium_salt", color=0xff88dc},
}) do
  bottle.first, bottle.count, bottle.bottom = 178 + (i - 1) * bottle_count, bottle_count, true
  tools[#tools+1] = bottle
end
for _, m in ipairs(require("materials")) do
  local title = m.name:gsub("_", " "):upper()
  tools[#tools+1] = {name=title, material=m.name, color=m.color}
end
local cut = require("cut")
tools.first_cut = #tools + 1
for i, tool in ipairs(cut) do
  tool.new_page = i == 1
  tools[#tools+1] = tool
end
tools[#tools+1] = cut.screen
tools.grab = grab
tools.erase = {name="ERASE", op="erase"}
tools.drag = {name="GRAB", op="drag"}

function tools.entry(t, shift)
  return shift and t.alternate or t
end

function tools.bind(props)
  for _, t in ipairs(tools) do
    if t.first then
      local variants = props[t.source]
      for size = 1, t.count do
        local prop = t.count == 1 and variants or variants[size]
        asset.bind_placement(t.first + size - 1, prop, t.background)
      end
    end
  end
end

return tools

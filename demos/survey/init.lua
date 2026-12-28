world.define_materials {
  prop="wood", flame="fire", vapor="smoke",
  tags={"wet","hot","player","slippery","wash"}, players={{tags={"player"}}},
  contacts={
    {source="#wet", player="player", effect="quench"},
    {source="#hot", player="player", effect="burn"},
  },
  materials={
    {name="rock", type="solid", color=0x495573},
    {name="wood", type="solid", color=0xbb663e, float=true, burn="fire", one_in=24},
    {name="sand", type="powder", color=0xffbb4d},
    {name="water", type="liquid", color=0x118adc, alpha=175, quench=true, tags={"wet","wash"}},
    {name="blood", type="liquid", color=0xba1236, alpha=218, quench=true, stain="K", edge="k", tags={"wet"}},
    {name="oil", type="liquid", color=0x78682b, density=80, burn="fuse", tags={"slippery"}},
    {name="fuse", type="explosive", color=0xfff4ae},
    {name="ember", type="source", color=0xff7530, hot=true, tags={"hot"}},
    {name="smoke", type="gas", color=0xb4b2bf, alpha=110, lifetime=30, expire="air"},
    {name="fire", type="gas", color=0xff492e, hot=true, lifetime=60, expire="smoke", tags={"hot"}},
  },
}

game.name = "Survey"
window.render_world = false

local left, top, sites = 1280, 384, 8
local function core_x(i)
  return left + (i - 1) * 64 + 28
end

function game.on_world()
  game.rules_version = "survey-1"
  world.map_generator {
    {kind="lua", x=left, width=sites*64, y=top, height=256, generate=require("strata")},
  }
  -- Leave all eight sites outside the initial area, even with --slow-chunks.
  world.layout = {initial={0, 0, 64, 64}}

  -- Chunks may finish on different ticks. Only publish a complete column.
  local oil, water = world.material_byte("oil"), world.material_byte("water")
  local function sample(x)
    local cells = world.cells(x, top, 8, 256)
    if not cells then return end
    return {cells=cells, oil=data.bytes_count(cells, oil), water=data.bytes_count(cells, water)}
  end

  local function request(i)
    local key = "core." .. i
    if net.topic[key] then return end
    for y = top, top + 255, 64 do world.chunk_request(core_x(i), y) end
    net.topic[key] = {loading=true}
    timer.every(1, function(id)
      local result = sample(core_x(i))
      if result then
        net.topic[key] = result
        timer.cancel(id)
      end
    end)
  end

  function game.on_start()
    request(1)
  end

  function net.on_message.drill(slot, i)
    if type(i) == "number" and i % 1 == 0 and i >= 1 and i <= sites then request(i) end
  end
end

local readers, bands = {}, {}
for i = 1, sites do readers[i] = net.topic_reader("core." .. i) end

local function layout(f)
  local width = math.floor((f.width - 32) / sites)
  local height = math.min(256, f.height - 112)
  local x = math.floor((f.width - width * sites) / 2)
  return x, math.floor((f.height - height) / 2), width, height
end

function window.on_event(e)
  if e.kind == "key_down" and e.key == "Escape" then return true end
  if not e.editable or e.kind ~= "button_down" or e.button ~= 1 then return end
  local x, y, w, h = layout(e)
  local i = math.floor((e.x - x) / w) + 1
  if i >= 1 and i <= sites and e.y >= y and e.y < y + h then net.send_host("drill", i) end
end

local next_site, next_step = 1, net.lobby.hz
function window.on_sample(s)
  if not s.editable or not s.demo or s.step < next_step then return end
  while next_site <= sites and net.topic["core." .. next_site] do
    next_site = next_site + 1
  end
  if next_site <= sites then
    net.send_host("drill", next_site)
    next_step = s.step + s.hz
  end
end

local colors = {rock=0x37465d, oil=0xffac52, water=0x4dc4eb}
-- Cache runs of equal material so each layer takes just one rectangle per column.
local function layers(cells)
  local runs = {}
  for col = 0, 7 do
    local start, material = 0, cells:byte(col + 1)
    for row = 1, 256 do
      local byte = cells:byte(row * 8 + col + 1)
      if byte ~= material then
        local color = colors[world.material_name(material)]
        runs[#runs + 1] = {col=col, start=start, stop=row, color=color}
        start, material = row, byte
      end
    end
  end
  return runs
end

function window.on_draw(f, ui)
  ui.rect(0, 0, f.width, f.height, 0x0d1726)
  if f.connecting then return end
  local left_edge, y, w, h = layout(f)
  local white, mint = 0xcde0ec, 0x85ebbd
  ui.text(left_edge, y - 44, "SURVEY   Click a site to drill", mint)
  ui.text(left_edge + w * sites - 104, y - 44, "OIL", colors.oil)
  ui.text(left_edge + w * sites - 56, y - 44, "WATER", colors.water)
  local best, richest, detail = 0, -1
  local dx = math.floor((w - 8) / 8)
  for i = 1, sites do
    local x = left_edge + (i - 1) * w
    local mid = x + math.floor(w / 2)
    local core, changed = readers[i]()
    ui.text(mid - 8, y - 20, "0" .. i, white)
    if core and core.cells then
      if changed then bands[i] = layers(core.cells) end
      if core.oil > richest then best, richest = i, core.oil end
      for _, r in ipairs(bands[i]) do
        -- Round edges up so a screen pixel samples floor(pixel * 256 / h).
        local a, b = math.ceil(r.start * h / 256), math.ceil(r.stop * h / 256)
        ui.rect(mid + (r.col - 4) * dx, y + a, dx, b - a, r.color)
      end
      ui.text(mid - 16, y + h + 8, string.format("%4d", core.oil), colors.oil)
      ui.text(mid - 16, y + h + 21, string.format("%4d", core.water), colors.water)
      local col = math.floor((f.x - mid) / dx) + 4
      local row = math.floor((math.floor(f.y) - y) * 256 / h)
      if col >= 0 and col < 8 and row >= 0 and row < 256 then
        local name = world.material_name(core.cells:byte(1 + row * 8 + col))
        detail = string.format("X %d   Y %d   %s", core_x(i) + col, top + row, name:upper())
        ui.rect(mid + (col - 4) * dx, math.floor(f.y), dx, 1, white)
      end
    else
      ui.rect(mid - 4 * dx, y, 8 * dx, h, 0x16273a)
      ui.grid(mid - 4 * dx + 4, y + 4, 8 * dx, h, 8, 0x3c566d)
      ui.text(mid - 16, y + math.floor(h / 2), core and "WAIT" or "SCAN", white)
    end
  end
  if best > 0 then
    ui.text(left_edge, y + h + 40, "MOST OIL   0" .. best, mint)
    local hint = detail or "Hover to inspect a cell"
    ui.text(left_edge + sites * w - 8 * #hint, y + h + 40, hint, white)
  end
end

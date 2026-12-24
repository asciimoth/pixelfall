game.name = "Survey"
game.render_world = false

local left, top, sites = 1280, 384, 8
local function core_x(i)
  return left + (i - 1) * 64 + 28
end

function game.on_world()
  game.rules_version = "survey-1"
  game.map_generator {
    {kind="lua", x=left, width=sites*64, y=top, height=256, generate=require("strata")},
  }
  -- Leave all eight sites outside the initial area, even with --slow-chunks.
  game.world_layout = {initial={0, 0, 64, 64}}

  -- Chunks may finish on different ticks. Only publish a complete column.
  local function sample(x)
    local slices = {}
    for y = top, top + 255, 64 do
      local bytes, origin = game.chunk(x, y)
      if not bytes then return end
      slices[#slices + 1] = game.texture_crop(bytes, 64, 64, x - origin, 0, 8, 64)
    end
    local cells = table.concat(slices)
    return {cells=cells, oil=game.bytes_count(cells, 6), water=game.bytes_count(cells, 4)}
  end

  local function request(i)
    local key = "core." .. i
    if game.topic[key] then return end
    for y = top, top + 255, 64 do game.chunk_request(core_x(i), y) end
    game.topic[key] = {loading=true}
    game.every(1, function(id)
      local result = sample(core_x(i))
      if result then
        game.topic[key] = result
        game.cancel(id)
      end
    end)
  end

  function game.on_start()
    request(1)
  end

  function game.on_message.drill(slot, i)
    if type(i) == "number" and i % 1 == 0 and i >= 1 and i <= sites then request(i) end
  end
end

local readers, bands = {}, {}
for i = 1, sites do readers[i] = game.topic_reader("core." .. i) end

local function layout(f)
  local width = math.floor((f.width - 32) / sites)
  local height = math.min(256, f.height - 112)
  local x = math.floor((f.width - width * sites) / 2)
  return x, math.floor((f.height - height) / 2), width, height
end

function game.on_event(e)
  if e.kind == "key_down" and e.key == "Escape" then return true end
  if not e.editable or e.kind ~= "button_down" or e.button ~= 1 then return end
  local x, y, w, h = layout(e)
  local i = math.floor((e.x - x) / w) + 1
  if i >= 1 and i <= sites and e.y >= y and e.y < y + h then game.send_host("drill", i) end
end

local next_site, next_step = 1, game.lobby.hz
function game.on_sample(s)
  if not s.editable or not s.demo or s.step < next_step then return end
  while next_site <= sites and game.topic["core." .. next_site] do
    next_site = next_site + 1
  end
  if next_site <= sites then
    game.send_host("drill", next_site)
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
        local color = colors[game.material_name(material)]
        runs[#runs + 1] = {col=col, start=start, stop=row, color=color}
        start, material = row, byte
      end
    end
  end
  return runs
end

function game.on_draw(f, ui)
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
        local name = game.material_name(core.cells:byte(1 + row * 8 + col))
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

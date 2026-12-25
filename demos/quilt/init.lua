world.define_materials {
  prop="wood",
  materials={
    {name="rock", type="solid", color=0x495573},
    {name="wood", type="solid", color=0xbb663e, float=true},
  },
}

game.name = "Quilt"
window.camera.x, window.camera.y = 344, 526

local palette = "NMDfJYao"
local left, top, size = 332, 412, 40

-- Reflect a four-by-four corner to make a complete patch.
local function pattern(seed)
  local colors = {"NDMJ", "NfaY", "DoaY", "NJfM", "oaYN"}
  local ink = colors[1 + rng.random_int(seed, 0, #colors)]
  local corner = rng.random_grid(seed, 0, 0, 4, 4, ink)
  local rows = {}
  for y = 1, 4 do
    local line = corner:sub(y * 4 - 3, y * 4)
    rows[y] = line .. line:reverse()
    rows[9 - y] = rows[y]
  end
  return table.concat(rows)
end

-- The clipboard and network are both external sources of image data.
local function valid(pixels)
  return type(pixels) == "string" and #pixels == 64 and not pixels:find("[^" .. palette .. "]")
end

function game.on_world(seed)
  game.rules_version = "quilt-1"
  local patch = asset.prop {width=size, height=size, anchor="bottom", material="rock"}

  local function stitch(i, pixels)
    local key = "patch." .. i
    local old = net.topic[key]
    if old then
      -- First writer per square per tick wins. At most 25 replacements.
      if old.tick == net.lobby.tick then return end
      world.destroy(old.id)
    end
    local image = asset.image(pixels, 8, 8)
    local x = left + ((i - 1) % 5) * size
    local y = top + math.floor((i - 1) / 5) * size
    local id = world.spawn(patch, x + size / 2, y + size / 2, image)
    image:release() -- The queued placement owns its copy.
    net.topic[key] = {id=id, pixels=pixels, tick=net.lobby.tick}
  end

  function game.on_start()
    world.add_active_zone(left, top, 5 * size, 5 * size)
    for i = 1, 25 do stitch(i, pattern(rng.seed_word(seed, i))) end
  end

  function net.on_message.stitch(slot, request)
    if type(request) ~= "table" or not valid(request.pixels) then return end
    local i = request.index
    if type(i) == "number" and i % 1 == 0 and i >= 1 and i <= 25 then
      stitch(i, request.pixels)
    end
  end
end

local pixels, brush, dragging = pattern(7), 6, false
local note = "C Copy   V Paste"
local function copy()
  window.clipboard = data.json_encode({pixels=pixels})
end

local function paste()
  return data.json_decode(window.clipboard)
end

-- Shrink the local editor in a narrow window. The shared props stay put.
local function editor(f)
  local step = math.min(25, math.floor((f.width / 2 - 40) / 8))
  return 308 - step * 8, step
end

local function square(f, x, y, length, count)
  if not f.in_view then return end
  local col = math.floor((f.world_x - x) / length)
  local row = math.floor((f.world_y - y) / length)
  if col >= 0 and col < count and row >= 0 and row < count then
    return row * count + col + 1
  end
end

function window.on_event(e)
  if e.kind == "button_up" or e.kind == "blur" or e.kind == "leave" then dragging = false end
  if e.kind == "key_down" and not e.repeated then
    if e.key == "Escape" then return true end
    if e.key == "C" then note = pcall(copy) and "Copied as JSON" or "Copy failed" end
    if e.key == "V" then
      local ok, data = pcall(paste)
      if ok and type(data) == "table" and valid(data.pixels) then
        pixels, note = data.pixels, "Pasted patch"
      else
        note = "Invalid patch"
      end
    end
  end
  if not e.editable then return end
  local x, step = editor(e)
  local cell = square(e, x, top, step, 8)
  if e.kind == "button_down" then
    local i = square(e, left, top, size, 5)
    if i then
      if e.button == 1 then
        net.send_host("stitch", {index=i, pixels=pixels})
      elseif e.button == 3 then
        local patch = net.topic["patch." .. i]
        if patch then pixels = patch.pixels end
      end
    elseif e.button == 1 then
      dragging = cell ~= nil
      local swatch = square(e, x, top + 204, step, 8)
      if swatch and swatch <= 8 then brush = swatch end
    end
  end
  if dragging and cell and (e.kind == "motion" or e.kind == "button_down") then
    pixels = pixels:sub(1, cell - 1) .. palette:sub(brush, brush) .. pixels:sub(cell + 1)
  end
end

local next_step, index = 1, 1
function window.on_sample(s)
  if not s.demo or not s.editable or s.step < next_step then return end
  pixels = pattern(rng.seed_word(s.slot, s.step))
  net.send_host("stitch", {index=index, pixels=pixels})
  index, next_step = index % 25 + 1, s.step + math.floor(s.hz / 2)
end

function window.on_draw(f, ui)
  if f.connecting then return end
  local origin, step = editor(f)
  local x, y = origin - f.left, top - f.world_top + f.top
  local quilt = left - f.left
  local dark, cream = 0x101a2b, 0xffedc2
  -- Frame the actual props. No local redraw of the shared quilt is needed.
  ui.rect(x - 12, y - 23, step * 8 + 24, 274, dark)
  ui.rect(quilt - 12, y - 23, 224, 23, dark)
  ui.rect(quilt - 12, y + 200, 224, 51, dark)
  ui.rect(quilt - 12, y, 12, 200, dark)
  ui.rect(quilt + 200, y, 12, 200, dark)
  ui.text(x, y - 16, "PATCH   Drag brush", cream)
  ui.text(quilt, y - 16, "QUILT   Click to stitch", cream)
  for i = 1, 64 do
    local px, py = x + (i - 1) % 8 * step, y + math.floor((i - 1) / 8) * step
    ui.rect(px, py, step - 1, step - 1, texture.color(pixels:byte(i)))
  end
  for i = 1, #palette do
    local px = x + (i - 1) * step
    ui.rect(px, y + 204, step - 1, step - 1, texture.color(palette:byte(i)))
    if brush == i then ui.rect(px - 1, y + 203, step + 1, step + 1, 0xffffff, true) end
  end
  ui.text(x, y + 235, note, cream)
  ui.text(quilt, y + 212, "Right-click to sample", cream)
  ui.text(quilt, y + 235, "5 x 5   SHARED", 0x89df91)
  local i = square(f, left, top, size, 5)
  if i then
    ui.rect(quilt + (i - 1) % 5 * size, y + math.floor((i - 1) / 5) * size,
            size, size, 0xffffff, true)
  end
end

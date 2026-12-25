world.define_materials {
  prop="wood",
  materials={
    {name="rock", type="solid", color=0x495573},
    {name="wood", type="solid", color=0xbb663e, float=true},
  },
}

game.name = "Halves"
window.camera.x, window.camera.y = 320, 512

local centers, top = {194, 320, 446}, 470
local function target(x, y)
  if y <= top or y >= top + 83 then return end
  for i, cx in ipairs(centers) do
    if math.abs(cx - x) <= 42 then return i end
  end
end

function game.on_world(seed)
  game.rules_version = "halves-1"
  local vase = require("vases")
  local shapes = {}
  for i, ink in ipairs({"roa", "vfJ", "dMS"}) do
    shapes[i] = {}
    for j = 1, 4 do
      local name = "vase." .. i .. "." .. j
      local id = texture.add(name, vase(rng.seed_xy(seed, i, j), ink))
      local prop = asset.prop {
        image=name, mask=name, material="rock", anchor="bottom", damage_group=i,
      }
      shapes[i][j] = {prop=prop, texture=id}
    end
  end

  local function start(number)
    local round = {number=number, vases={}, done=0}
    for i, x in ipairs(centers) do
      local shape = shapes[i][1 + (number - 1) % #shapes[i]]
      local id = world.spawn(shape.prop, x, top + 42)
      round.vases[i] = {id=id, texture=shape.texture}
    end
    net.topic.round = round
  end

  function game.on_start()
    world.add_active_zone(64, 384, 512, 256)
    start(1)
  end

  function net.on_message.slice(slot, request)
    local round = net.topic.round
    if not round or type(request) ~= "table" or request.round ~= round.number then return end
    if request.next == true and round.done == #centers then
      -- Detached fragments no longer have instance IDs. Clear the table
      -- with one disk and wait for the solver to remove the empty masks.
      world.cut(320, 512, 240)
      net.topic.round = nil
      timer.after(1, function() start(round.number + 1) end)
      return
    end
    local x, y = request.x, request.y
    if type(x) ~= "number" or type(y) ~= "number" or x % 1 ~= 0 or y % 1 ~= 0 then return end
    local i = target(x, y)
    if not i or round.vases[i].cut then return end
    round.vases[i].cut = y
    net.topic.round = round
    for col = centers[i] - 12, centers[i] + 11 do world.cut(col, y, 0) end
  end

  function world.on_prop(id, event, fragments)
    local round = net.topic.round
    if not round or event ~= "fractured" or fragments ~= 2 then return end
    for i, item in ipairs(round.vases) do
      if item.id == id then
        -- Only the principal fragment keeps the ID. Both inherit the group.
        for _, piece in ipairs(world.props{group=i}) do
          if piece.anchored then item.base = piece.pixels else item.lid = piece.pixels end
        end
        round.done = round.done + 1
        net.topic.round = round
        return
      end
    end
  end
end

local read_round = net.topic_reader("round")
function window.on_event(e)
  if e.kind == "key_down" and e.key == "Escape" then return true end
  if not e.editable then return end
  local round = read_round()
  if not round then return end
  if e.kind == "key_down" and e.key == "R" and not e.repeated then
    net.send_host("slice", {round=round.number, next=true})
  elseif e.kind == "button_down" and e.button == 1 and e.in_view then
    local x, y = e.world_x, e.world_y
    if target(x, y) then net.send_host("slice", {round=round.number, x=x, y=y}) end
  end
end

-- The automatic player can use the same image a client receives. Exclude
-- the saw row itself when comparing the two surviving areas.
local function best_cut(id)
  local pixels, width, height = texture.get(id)
  if not pixels then return end
  local above, below = 0, #pixels - data.bytes_count(pixels, 0)
  local best, smallest = nil, #pixels
  for y = 0, height - 1 do
    local row = pixels:sub(y * width + 1, (y + 1) * width)
    local count = width - data.bytes_count(row, 0)
    below = below - count
    local diff = math.abs(above - below)
    if above > 0 and below > 0 and diff < smallest then best, smallest = y, diff end
    above = above + count
  end
  return best
end

local next_step = net.lobby.hz
function window.on_sample(s)
  if not s.demo or not s.editable or s.step < next_step then return end
  local round = read_round()
  if not round then return end
  next_step = s.step + s.hz
  for i, item in ipairs(round.vases) do
    if not item.cut then
      local row = best_cut(item.texture)
      if row then net.send_host("slice", {round=round.number, x=centers[i], y=top + row}) end
      return
    end
  end
  if round.done == #centers then net.send_host("slice", {round=round.number, next=true}) end
end

function window.on_draw(f, ui)
  if f.connecting then return end
  local round = read_round()
  if not round then return end
  local y = top - f.world_top + f.top
  local mouse = math.floor(f.y)
  local hover = f.in_view and target(f.world_x, f.world_y)
  local dark, cream, mint = 0x111a30, 0xffebba, 0x86ecc4
  local left = centers[1] - f.left - 62
  ui.rect(left, y - 94, 376, 40, dark)
  ui.text(left + 12, y - 78, "HALVES   Click to split each vase equally", cream)
  local total = 0
  for i, item in ipairs(round.vases) do
    local cx = centers[i] - f.left
    ui.rect(cx - 48, y + 84, 96, 6, dark)
    for dy = 0, 84, 7 do
      local length = dy % 14 == 0 and 10 or 4
      ui.line(cx - 42, y + dy, cx - 42 + length, y + dy, dark)
    end
    if item.base then
      local diff = math.abs(item.base - item.lid)
      total = total + diff
      ui.rect(cx - 62, y + 100, 124, 38, dark)
      ui.text(cx - 52, y + 107, string.format("%4d vs %4d", item.lid, item.base), cream)
      ui.text(cx - 40, y + 123, "OFF BY " .. diff, mint)
    end
    if item.cut or hover == i then
      local row = item.cut and item.cut - top + y or mouse
      ui.line(cx - 42, row, cx + 42, row, item.cut and dark or 0xffffff)
    end
  end
  if round.done == #centers then
    ui.text(left + 12, y - 63, "TOTAL ERROR " .. total .. " pixels   R Next set", mint)
  end
end

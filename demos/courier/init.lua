game.name = "Courier"
game.camera.x, game.camera.y = 320, 512
game.margin_top = 24
game.frame_details = true

local lanes = {526, 456, 596, 386, 666}
local west, east = 56, 584

function game.on_world(seed)
  game.rules_version = "courier-1"
  require("skyline")(game.seed_word(seed, 0))
  local gaps = {}
  for i = 1, 4 do
    gaps[i] = {x=120 * i + game.random_int(seed, i, 30), width=18 + 3 * i}
  end
  local roofs = require("roofs")({lanes=lanes, gaps=gaps})
  game.map_generator({
    {kind="lua", x=0, y=320, width=640, height=384, generate=roofs},
  }, {{x=0, y=320, columns=10, rows=6}})

  function game.on_player_join(slot)
    game.topic["route." .. slot] = {deliveries=0, falls=0}
    game.place_player(slot, west - 3, lanes[slot + 1] - 10)
  end

  function game.on_player_leave(slot)
    game.topic["route." .. slot] = nil
  end

  function game.on_tick()
    for _, p in ipairs(game.players()) do
      local key = "route." .. p.slot
      local route = game.topic[key]
      local right = route.deliveries % 2 == 0
      local floor_y = lanes[p.slot + 1]
      local jump = p.input and p.input.op == "jump"
      -- Placement takes effect after callbacks. The first tick has no position.
      if p.x then
        local x = math.floor(p.x + 3)
        if p.y > floor_y + 18 then
          route.falls = route.falls + 1
          game.topic[key] = route
          game.place_player(p.slot, (right and west or east) - 3, floor_y - 10)
        elseif (right and x >= east) or (not right and x <= west) then
          route.deliveries = route.deliveries + 1
          game.topic[key] = route
          right = not right
        elseif p.grounded and p.input and p.input.up then
          -- The automatic runner sees the same terrain as a human runner.
          jump = game.cell(x + (right and 10 or -10), floor_y) == "air"
        end
      end
      -- Replace the sealed sample. Players control jump timing, the host steers.
      game.input[p.slot] = {right=right, left=not right, op=jump and "jump" or "idle"}
    end
  end
end

function game.on_event(e)
  if e.kind ~= "key_down" or e.repeated then return end
  if e.key == "Escape" then return true end
  if e.editable and e.key == "Space" and e.pending == 0 then game.press {op="jump"} end
end

function game.on_sample(s)
  return {up=s.demo}
end

function game.on_draw(f, ui)
  ui.rect(0, 0, f.width, f.top, 0x11182c)
  ui.text(12, 8, "COURIER   Space to jump on gold   Reach the flag", 0xffdb87)
  if f.connecting then return end
  -- Follow the local runner when a resized window cannot show the course.
  if f.width < 600 or f.height < 376 then
    game.camera.follow = nil
  else
    game.camera.x, game.camera.y = 320, 512
  end
  ui.push_clip(0, f.top, f.width, f.height)
  for _, p in ipairs(f.players) do
    local route = game.topic["route." .. p.slot]
    local y = lanes[p.slot + 1] - f.world_top + f.top
    if route then
      local right = route.deliveries % 2 == 0
      local x = (right and east or west) - f.left
      local color = p.color
      ui.rect(x, y - 28, 2, 28, 0x131c32)
      ui.rect(x + 2, y - 28, 14, 9, color)
      local label = string.format("P%d  %d delivered  %d falls",
                                  p.slot + 1, route.deliveries, route.falls)
      local left = math.floor(f.width / 2) - 4 * #label
      ui.rect(left - 4, y + 14, 8 * #label + 8, 12, 0x11182c)
      ui.text(left, y + 16, label, color)
      if p.x then
        ui.rect(p.x - 2, p.y - 6, 10, 3, color)
      end
    end
  end
  ui.pop_clip()
end

game.name = "Castle siege"
game.seed = 57017
game.rules_version = "1"
window.camera.x, window.camera.y = 384, 382

world.define_materials {
  prop="wood", flame="fire", vapor="steam",
  materials={
    {name="rock", type="solid", color=0x505972, pattern="brick"},
    {name="wood", type="solid", color=0xa5744d, pattern="plank", burn="fire", one_in=18},
    {name="glass", type="solid", color=0x82b1b3, hardness=2, crack=4,
     shard_material="grit", shard_min_pixels=8},
    {name="grit", type="powder", color=0xbcad8d},
    {name="water", type="liquid", color=0x2687ba, alpha=175, quench=true},
    {name="fire", type="gas", color=0xfd6228, hot=true, lifetime=55, expire="smoke"},
    {name="smoke", type="gas", color=0x645c6e, alpha=140, lifetime=80, expire="air"},
    {name="steam", type="gas", color=0xc2d6e5, alpha=140, lifetime=55, expire="air"},
  },
}

local perches = {{119, 372}, {216, 421}, {543, 421}, {598, 375}, {666, 408}}
local barricades = {292, 325, 432, 471}
local speed = 16

function game.on_world(seed)
  world.layout = {initial={0, 128, 768, 448}}
  local layers = {}
  local function fill(material, x, y, w, h)
    layers[#layers+1] = {kind="fill", material=material, x=x, y=y, width=w, height=h}
  end
  fill("rock", 48, 476, 672, 64)
  fill("air", 354, 476, 60, 24)
  fill("water", 354, 482, 60, 18)
  for _, perch in ipairs(perches) do
    local x, y = perch[1], perch[2]
    fill("rock", x-28, y, 56, 9)
    fill("rock", x-10, y+9, 20, 476-y-9)
  end
  for _, x in ipairs(barricades) do
    fill("rock", x-14, 438, 28, 38)
  end
  world.map_generator(layers)

  local arrow = asset.image(texture.rows({
    "t.....ll.", "ttbbbbSSS", "t.....ll.",
  }, "."))
  for _, burning in ipairs({false, true}) do
    asset.bind_projectile(asset.prop {image=arrow, mask=arrow, layer="background",
                                     speed=speed, attach=true, burning=burning})
  end
  local screen = asset.prop {width=18, height=42, material="wood"}
  local pane = asset.prop {width=12, height=24, material="glass"}
  local supply = asset.prop {width=14, height=12, liquid="water", volume=100}
  local guards = {}
  local hits, prop_hits, fire_hits, knockouts = 0, 0, 0, 0
  local scores, respawn = {}, {}

  world.damage_sources.props = {"arrow", "burn", "impact"}
  world.damage_handlers.props = {
    function(e)
      if e.kind == "arrow" then prop_hits = prop_hits + 1 end
    end,
    "carve",
  }
  world.damage_sources.players = {"arrow", "burn", "fall"}
  function world.damage_handlers.players(e)
    local slot = e.slot
    if e.kind == "arrow" then
      hits = hits + 1
      if e.burning then fire_hits = fire_hits + 1 end
      world.particle("grit", e.x, e.y, slot < 2 and -2 or 2, -3)
    end
    if respawn[slot] or (e.kind == "burn" and tonumber(e.tick)%8 ~= 0) then return end
    scores[slot] = (scores[slot] or 0) + e.amount
    net.topic["hits." .. slot] = scores[slot]
    if scores[slot] >= 8 then respawn[slot] = tonumber(e.tick) + 36 end
  end

  local function place(slot)
    local perch = perches[slot+1]
    world.place_player(slot, perch[1]-3, perch[2]-10)
  end

  local function shore_up(wave)
    -- Replace the gate screens during the breaks. The debris stays on the field.
    for i, x in ipairs(barricades) do
      local dx = rng.random_int(seed, wave*#barricades+i, 7)-3
      if guards[i] then world.destroy(guards[i]) end
      guards[i] = world.spawn(screen, x+dx, 416)
      world.spawn(pane, x+dx, 381)
      world.spawn(supply, x+dx+(i%2 == 0 and -15 or 15), 467)
    end
  end

  function game.on_start()
    world.add_active_zone(0, 128, 768, 448)
    for _, p in ipairs(world.players()) do place(p.slot) end
    shore_up(0)
  end

  function game.on_tick(tick)
    local step = tonumber(tick)
    local players = world.players()
    if step == 500 then
      print(string.format("Siege   prop_hits=%d   player_hits=%d   burning_hits=%d   knockouts=%d",
                          prop_hits, hits, fire_hits, knockouts))
      if #players == 5 then
        assert(prop_hits >= 30 and hits >= 30 and fire_hits >= 5 and knockouts > 0,
               "The siege missed its prop or player damage workload")
      end
    end
    if step%120 == 0 and step < 500 then shore_up(step/120) end
    for _, p in ipairs(players) do
      local slot = p.slot
      local input = {}
      local ready = respawn[slot]
      if ready then
        if p.x then
          world.remove_player(slot)
          knockouts = knockouts + 1
        elseif step == ready then
          scores[slot], respawn[slot] = 0, nil
          net.topic["hits." .. slot] = 0
          place(slot)
        end
      elseif p.x and step >= 18 and step < 477 then
        local phase = step%120
        if phase >= 95 then
          local home = perches[slot+1][1]-3
          input.left, input.right = p.x > home+2, p.x < home-2
        elseif (step+slot%2)%5 == 0 then
          local volley = math.floor(step/5)
          local target = slot < 2 and 3+(volley+slot)%3 or 1+(volley+slot)%2
          local opponent = players[target]
          local gate = slot < 2 and 1 or 3
          local x, y = barricades[gate+(volley+slot)%2], 407-6*(volley%4)
          if volley%3 ~= 0 and opponent and opponent.x then
            x, y = opponent.x+3, opponent.y+5
          end
          local flight = math.abs(x-p.x-3)/speed
          input.op = volley%4 == 0 and "shoot_fire_arrow" or "shoot_arrow"
          input.x, input.y = math.floor(x), math.floor(y-0.054*flight*flight)
        end
      end
      world.input[slot] = input
    end
  end
end

function window.on_event(e)
  return e.kind == "key_down" and e.key == "Escape"
end

game.name = "Timber slide"
game.seed = 57017
game.rules_version = "1"
window.camera.x, window.camera.y = 384, 437

world.define_materials {
  prop="wood",
  materials={
    {name="rock", type="solid", color=0x4c5363, pattern="brick"},
    {name="soil", type="solid", color=0x846249},
    {name="wood", type="solid", color=0xb08451, float=true},
    {name="scree", type="powder", color=0xc8a777},
    {name="water", type="liquid", color=0x247ab2, alpha=180},
  },
}

local hillsides = {72, 283, 494}
local function ground(i) return 461 + 6*i end

function game.on_world(seed)
  world.layout = {initial={0, 192, 768, 448}}
  local layers = {}
  local function fill(material, x, y, w, h)
    layers[#layers+1] = {kind="fill", material=material, x=x, y=y, width=w, height=h}
  end
  for d, x in ipairs(hillsides) do
    fill("rock", x-8, 229, 8, 347)
    fill("rock", x+194, 494, 8, 82)
    fill("rock", x, 563, 194, 13)
    for i = 0, 17 do
      local y = ground(i/2)
      fill("soil", x+10*i, y, 10, 563-y)
    end
    fill("water", x+166, 522, 28, 41)
    -- Two rockfall dams feed each stand. The upper batch reaches the trees
    -- after the lower batch has built up a bed of loose scree.
    fill("rock", x, 325, 160, 8)
    fill("rock", x+160, 273, 7, 60)
    local offset = rng.random_int(seed, d, 8)
    fill("scree", x, 283+offset, 160, 42-offset)
    fill("rock", x, 267, 160, 7)
    fill("rock", x+160, 229, 7, 45)
    fill("scree", x, 229+offset, 160, 38-offset)
  end
  fill("rock", 348, 210, 72, 8)
  world.map_generator(layers)

  local crown = asset.image(texture.rows({
    ".....g.....", "....ggg....", "...gJggg...", "..ggggggg..",
    "....ggg....", "..gJggggg..", ".ggggggggg.", "ggggJgggggg",
    "....bbb....", ".....b.....", ".....b.....", ".....b.....",
  }, "."))
  local fir = asset.prop {image=crown, mask=crown, width=19, height=48,
                          pivot="bottom_center", anchor="bottom", layer="background",
                          collide_while_anchored=false, damage_group=1}
  local trees, overlapped = {}, {}
  local peak_detached = 0

  function game.on_start()
    world.add_active_zone(0, 192, 768, 448)
    world.place_player(0, 380, 200)
    for d, x in ipairs(hillsides) do
      trees[d] = {}
      for i = 0, 8 do
        local tx, y = x+5+i*20, ground(i)-1
        -- Keep the sloped soil out of the bottom of the trunk mask.
        trees[d][i+1] = {x=tx, y=y}
        world.spawn(fir, tx, y)
      end
    end
  end

  local function sample_overlap(d)
    for _, tree in ipairs(trees[d]) do
      for y = tree.y-20, tree.y-6 do
        if world.cell(tree.x, y) == "scree" then
          overlapped[tree] = true
          break
        end
      end
    end
  end

  function game.on_tick(tick)
    local step = tonumber(tick)
    local input = {}
    for d, x in ipairs(hillsides) do
      local phase = step-20-55*(d-1)
      if phase == 0 or phase == 19 or phase == 37 then
        world.cut(x+27+3*phase, 329, 22)
      elseif phase == 106 or phase == 125 or phase == 143 then
        world.cut(x+27+3*(phase-106), 270, 22)
      end
      if phase >= 65 and phase <= 190 and phase%5 == 0 then sample_overlap(d) end
      if phase == 195 or phase == 225 or phase == 255 then
        local first = 1+(phase-195)/30
        input = {op="custom", x=trees[d][first].x, y=trees[d][first].y-8}
        for i = first, #trees[d], 3 do
          local tree = trees[d][i]
          world.cut(tree.x, tree.y-8, 4)
        end
      end
    end
    world.input[0] = input
    if step%20 == 0 and step >= 220 and step <= 440 then
      local detached = 0
      for _, p in ipairs(world.props{group=1}) do
        if p.enabled and p.background and not p.anchored and p.pixels >= 30 then
          detached = detached + 1
        end
      end
      peak_detached = math.max(peak_detached, detached)
    end
    if step == 500 then
      local passed = 0
      for _ in pairs(overlapped) do passed = passed + 1 end
      print(string.format("Timber slide   trees_crossed_by_scree=%d   peak_detached_crowns=%d",
                          passed, peak_detached))
      assert(passed >= 15 and peak_detached >= 18, "The slide missed its tree and powder workload")
    end
  end
end

function window.on_event(e)
  return e.kind == "key_down" and e.key == "Escape"
end

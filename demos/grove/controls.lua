-- Both roles use the same placement ID. Only the host needs the tree asset.
return function(sapling)
  window.margin_top = 20
  window.margin_bottom = 0
  local keys, planting = {}, false

  local function inside(f)
    return f.x >= 0 and f.x < f.width and f.y >= f.top and f.y < f.top + f.height
  end

  function window.on_event(e)
    if e.kind == "blur" or not e.editable then keys = {} end
    if e.kind == "key_up" then keys[e.key] = nil end
    if e.kind == "key_down" and e.key == "Escape" then return true end
    if not e.editable then return end

    if e.kind == "key_down" and not e.repeated then
      keys[e.key] = true
      if e.key == "Tab" then planting = not planting end
      if e.key == "W" then window.press {op = "jump"} end
      if e.key == "R" then window.press {op = "custom"} end
    elseif e.kind == "button_down" and inside(e) then
      local x = e.left + math.floor(e.x)
      local y = e.world_top + math.floor(e.y) - e.top
      if e.button == 3 then
        window.press {op = "cut", x = x, y = y}
      elseif e.button == 1 and planting then
        window.press {op = "place", prop = sapling, x = x, y = y}
      elseif e.button == 1 then
        window.press {op = "fill", material = "sand", x = x, y = y}
      end
    end
  end

  function window.on_sample(s)
    if not s.window then return end
    if keys.A == keys.D then return {} end
    return {left = keys.A, right = keys.D}
  end

  function window.on_draw(f, ui)
    if f.connecting then return end
    ui.rect(0, 0, f.width, f.top, 0x10162c)
    ui.text(8, 6, planting and "SAPLING" or "SAND", planting and 0x89df91 or 0xffcc72)
    ui.text(84, 6, "TAB switch   Left click use   Right click cut", 0xc2cae0)
    if not inside(f) or f.slot < 0 then return end
    local x, y = math.floor(f.x), math.floor(f.y)
    if planting then
      ui.outline(x, y, sapling, false, 0x89df91, 0x111827)
    else
      ui.ring(x, y, 6, 0xffcc72)
    end
  end
end

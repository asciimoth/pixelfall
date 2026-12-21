return function(props)
  local wood = 0xffbd76
  local function bind(label, variants, slot, position, color, background, alternate)
    game.bind_tool(label, variants, {
      slot = slot, position = position, color = color,
      background = background, alternate = alternate,
    })
  end
  bind("BEAM", props.beam, 64, 7, wood, true, 65)
  bind("BOX", props.box, 65, 10, wood, true)
  bind("BOAT", props.boat, 66, 9, wood, true)
  bind("BARREL", props.barrel, 67, 11, wood, true)
  bind("FIR", props.fir, 68, 15, 0x89df91, false)
  bind("BOMB", props.bomb, 69, 16, 0xff9155, true)
end

return function(lifetime)
  game.texture_binding.robe = game.texture_add("archer", game.texture_rows({
    "....CC#..",
    "...CSSC#.",
    "...C#YY#.",
    "....#Y#..",
    "...CCCd#b",
    "..#dCCCbb",
    "..#CdCC#b",
    ".#CCddd#.",
    "#dd####..",
    "...#..#..",
  }, "."))
  local shaft = game.image(game.texture_rows({
    "t......l.",
    "ttbbbbbSS",
    "t......l.",
  }, "."))
  local arrow = game.prop {
    image=shaft, mask=shaft, layer="background", speed=18,
  }
  game.bind_projectile(arrow)
  arrow:release()
  shaft:release()

  local face = game.image(game.texture_rows({
    "...###...",
    ".##ooo##.",
    ".#oYYYo#.",
    "#oYoooYo#",
    "#oYoYoYo#",
    "#oYoooYo#",
    ".#oYYYo#.",
    ".##ooo##.",
    "...###...",
  }, "."))
  local target = game.prop {
    image=face, mask=face, material="rock", width=36, height=36,
    fuse=lifetime, radius=20, reach=48, damage_group=1,
  }
  face:release()

  local trim = game.image("YYYYYmmDmDNNNNN", 5, 3)
  local shelf = game.prop {
    image=trim, material="rock", width=54, height=6, anchor="bottom",
  }
  trim:release()
  return target, shelf
end

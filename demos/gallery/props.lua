return function(lifetime)
  texture.binding.robe = texture.add("archer", texture.rows({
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
  local shaft = asset.image(texture.rows({
    "t......l.",
    "ttbbbbbSS",
    "t......l.",
  }, "."))
  local arrow = asset.prop {
    image=shaft, mask=shaft, layer="background", speed=18,
  }
  asset.bind_projectile(arrow)
  arrow:release()
  shaft:release()

  local face = asset.image(texture.rows({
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
  local target = asset.prop {
    image=face, mask=face, material="rock", width=36, height=36,
    fuse=lifetime, radius=20, reach=48, damage_group=1,
  }
  face:release()

  local trim = asset.image("YYYYYmmDmDNNNNN", 5, 3)
  local shelf = asset.prop {
    image=trim, material="rock", width=54, height=6, anchor="bottom",
  }
  trim:release()
  return target, shelf
end

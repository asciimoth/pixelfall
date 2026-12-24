-- Make a repeating city tile at one third resolution. Each block of four
-- columns shares a roof height, but the lights vary from window to window.
return function(seed)
  local roofs = game.random_grid(seed, 0, 0, 80, 1, 34, nil, 4)
  local lights = game.noise_grid(game.seed_word(seed, 0), 0, 0, 80, 80, 3)
  local windows = game.bytes_map(lights, ("d"):rep(192) .. ("m"):rep(48) .. ("s"):rep(16))
  local pixels = {}
  for y = 0, 79 do
    for x = 1, 80 do
      local roof = roofs:byte(x) + 4
      local i = y * 80 + x
      if y < roof then
        pixels[i] = 0
      elseif y > roof and y % 2 == 0 and x % 4 ~= 0 then
        pixels[i] = windows:byte(i)
      else
        pixels[i] = string.byte("#")
      end
    end
  end
  local city = game.texture_resize(game.bytes_pack(pixels), 80, 80, 240, 240)
  game.texture_add("city", city, 240, 240)
  for tile = 13, 18 do game.texture_binding.sky[tile] = "city" end
end

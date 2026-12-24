-- Each profile has seven control points. All rows share a solid spine, so
-- removing any interior row leaves exactly two connected components.
return function(seed, palette)
  local widths, rows = {}, {}
  for i = 1, 7 do widths[i] = 3 + game.random_int(seed, i, 10) end
  for y = 0, 83 do
    local i, t = 1 + math.floor(y / 14), y % 14 / 14
    local r = math.floor(game.lerp(widths[i], widths[i + 1], t))
    local pad = ("."):rep(12 - r)
    local body = palette:sub(2, 2)
    if y % 14 < 2 then body = "Y" end
    local side = palette:sub(1, 1)
    rows[y + 1] = pad .. side .. palette:sub(3) .. body:rep(2 * r - 4) .. side:rep(2) .. pad
  end
  return game.texture_rows(rows, ".")
end

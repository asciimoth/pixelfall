assert(... == "map.terrain")
return function(chunk)
  chunk:fill("wood", 0, 40, 64, 2)
  chunk:stamp("moss", -1, 40)
end

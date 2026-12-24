local castle = require("map.castle")

return function(saved_seed)
  return function(chunk)
    castle(chunk, saved_seed)
  end
end

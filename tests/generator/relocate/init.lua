local castle = require("map.castle")

return function(config)
  return function(chunk)
    castle(chunk, config.castle_seed)
  end
end

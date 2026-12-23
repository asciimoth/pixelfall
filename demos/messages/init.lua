game.name = "Messages"
game.render_world = false

-- Keep the display separate from delivery. The host also runs without a window.
local monitor = require("monitor")

function game.on_role(role)
  game.title = "Messages (" .. role .. ")"
  if role == "host" then
    game.map_generator("worker")

    -- Even in solo play the map worker has its own Lua state.
    local function ping()
      local lobby = game.lobby()
      game.send_map("ping", lobby.tick)
      monitor.sent("WORKER", "ping", lobby.tick)
      if lobby.count > 1 then
        game.broadcast("ping", lobby.tick)
        monitor.sent("ALL", "ping", lobby.tick)
      end
    end

    function game.on_start()
      ping()
      game.every(120, ping)
    end

    function game.on_map_message(topic, bytes)
      monitor.received("WORKER", topic, bytes)
    end

    game.on_message("hello", function(slot, request)
      if type(request) ~= "table" or request.ready ~= true then return end
      local player = "P" .. (slot + 1)
      monitor.received(player, "hello", request)
      local reply = {player=player}
      game.send_client(slot, "welcome", reply)
      monitor.sent(player, "welcome", reply)
    end)

    game.on_message("pong", function(slot, tick)
      if type(tick) == "string" and #tick <= 20 and tick:match("^%d+$") then
        monitor.received("P" .. (slot + 1), "pong", tick)
      end
    end)
  else
    function game.on_start()
      local request = {ready=true}
      game.send_host("hello", request)
      monitor.sent("HOST", "hello", request)
    end

    game.on_message("welcome", function(reply)
      monitor.received("HOST", "welcome", reply)
    end)

    game.on_message("ping", function(tick)
      monitor.received("HOST", "ping", tick)
      game.send_host("pong", tick)
      monitor.sent("HOST", "pong", tick)
    end)
  end
end

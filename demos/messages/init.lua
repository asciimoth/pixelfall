game.name = "Messages"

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

    function game.on_client_message(slot, topic, bytes)
      local player = "P" .. (slot + 1)
      if topic == "hello" and bytes == "" then
        monitor.received(player, topic, bytes)
        game.send_client(slot, "welcome", player)
        monitor.sent(player, "welcome", player)
      elseif topic == "pong" and bytes:match("^%d+$") and #bytes <= 20 then
        monitor.received(player, topic, bytes)
      end
    end
  else
    function game.on_start()
      game.send_host("hello", "")
      monitor.sent("HOST", "hello", "")
    end

    function game.on_host_message(topic, bytes)
      monitor.received("HOST", topic, bytes)
      if topic == "ping" then
        game.send_host("pong", bytes)
        monitor.sent("HOST", "pong", bytes)
      end
    end
  end
end

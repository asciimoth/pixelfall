game.name = "Messages"
window.render_world = false

-- Keep the display separate from delivery. The host also runs without a window.
local monitor = require("monitor")

function game.on_role(role)
  window.title = "Messages (" .. role .. ")"
  if role == "host" then
    local function ping()
      local tick = net.lobby.tick
      if net.lobby.count > 1 then
        net.broadcast("ping", tick)
        monitor.sent("ALL", "ping", tick)
      end
    end

    function game.on_start()
      ping()
      timer.every(120, ping)
    end

    function net.on_message.ping(slot, tick)
      if slot == 0 then monitor.received("P1", "ping", tick) end
    end

    function net.on_message.hello(slot, request)
      if type(request) ~= "table" or request.ready ~= true then return end
      local player = "P" .. (slot + 1)
      monitor.received(player, "hello", request)
      local reply = {player=player}
      net.send_client(slot, "welcome", reply)
      monitor.sent(player, "welcome", reply)
    end

    function net.on_message.pong(slot, tick)
      if type(tick) == "string" and #tick <= 20 and tick:match("^%d+$") then
        monitor.received("P" .. (slot + 1), "pong", tick)
      end
    end
  else
    function game.on_start()
      local request = {ready=true}
      net.send_host("hello", request)
      monitor.sent("HOST", "hello", request)
    end

    function net.on_message.welcome(reply)
      monitor.received("HOST", "welcome", reply)
    end

    function net.on_message.ping(tick)
      monitor.received("HOST", "ping", tick)
      net.send_host("pong", tick)
      monitor.sent("HOST", "pong", tick)
    end
  end
end

return function()
  function game.on_main_message(topic, bytes)
    if topic == "ping" then game.send_main("pong", bytes) end
  end

  -- This worker handles messages and leaves every terrain chunk empty.
  return function() end
end

game.name = "Canvas benchmark"

local w, h = 256, 256
local a, b = game.canvas(w, h), game.canvas(w, h, 0xff6688, 128)
local colors = {0x16152e, 0x33254a, 0xba475b, 0xfe8c60, 0xffdd87}
local function measure(label, action)
    action()
    collectgarbage()
    local start = os.clock()
    for i = 1, 100 do action() end
    local us = (os.clock() - start) * 10000
    print(string.format("%-24s %8.1f us/call  %6.1f Mpixel/s", label, us, w*h/us))
end

measure("fill", function() a:fill(0x284676) end)
measure("vertical gradient", function() a:gradient(0x221944, 0xffefb1) end)
measure("horizontal gradient", function() a:gradient(0x221944, 0xffefb1, true) end)
measure("copy", function() a:blit(b, 0, 0, 255, "copy") end)
measure("source over", function() a:blit(b, 0, 0) end)
measure("noise x4", function() a:noise(7, 32, 4) end)
measure("blur radius 2", function() a:blur(2) end)
measure("blur radius 32", function() a:blur(32) end)
a:noise(7, 32, 4)
measure("dither", function() a:ramp(colors, true) end)
measure("indexed export", function() a:indexed() end)

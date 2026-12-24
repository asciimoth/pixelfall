game.name = "Magic Circles"
window.render_world = false
game.seed = 15

local seal = require("seal")
local floor = math.floor
local wide = {w=640, h=384, center=178, previews=178, spacing=232}
local tall = {w=384, h=640, center=232, previews=470, spacing=90}
local night, gold, paper, muted = 0x06081a, 0xf5be72, 0xffedcc, 0x877399
local hz, fps = net.lobby.hz, 20
local seed = 0ULL + game.seed
local title, draw, ink, glow, halo
local shift, paused, hidden = 0, false, false
local elapsed, previous, frame, cast = 0

-- LuaJIT unsigned arithmetic keeps all 64 bits and wraps at either end.
function game.on_world(value)
    seed = 0ULL
    for digit in value:gmatch("%d") do
        seed = seed*10 + tonumber(digit)
    end
end

local function stars(w, h)
    local c = canvas.new(w, h)
    c:noise(43, 95, 6)
    c:ramp({night, night, 0x0c0e29, 0x17163b, 0x2b2051}, true)
    for i = 1, 870 do
        local x, y = rng.random_int(42, i, w), rng.random_int(42, 900+i, h)
        if i%41 == 0 and y > 60 and y < h-60 then
            c:line(x-2, y, x+2, y, muted)
            c:line(x, y-3, x, y+3, muted)
            c:point(x, y, paper)
        else
            c:point(x, y, i%7 == 0 and muted or 0x3d3764)
        end
    end
    return c
end

local function preview(p, side, label)
    local plate, x, y = p.plate, p.w/2 + side*p.spacing, p.previews
    local mini = seal(string.format("%u", seed+side), true)
    local outline, light = mini(0, 0)
    local radius = floor(outline:size()/2)
    plate:blit(light, x-radius, y-radius)
    plate:blit(outline, x-radius, y-radius, 175)
    plate:text(x-#label*3, y+68, label, paper)
    local tip = x + side*(#label*3+13)
    plate:line(tip-side*5, y+66, tip, y+71, gold)
    plate:line(tip, y+71, tip-side*5, y+76, gold)
end

local function controls(p)
    local plate = p.plate
    local function key(x, y, name, action)
        local w = #name*6+10
        plate:rect(x, y, w, 16, 0x242142)
        plate:rect(x, y, w, 16, muted, nil, true)
        plate:text(x+5, y+4, name, gold)
        plate:text(x+w+7, y+4, action, paper)
    end
    local play = paused and "Play" or "Pause"
    if p == tall then
        key(45, 570, "< >", "Browse")
        key(151, 570, "Space", "Cast")
        key(257, 570, "C", "Color")
        key(105, 598, "P", play)
        key(211, 598, "H", "Hide UI")
    else
        key(65, 357, "< >", "Browse")
        key(183, 357, "Space", "Cast")
        key(299, 357, "C", "Color")
        key(395, 357, "P", play)
        key(490, 357, "H", "Hide UI")
    end
end

local function corners(p)
    local plate = p.plate
    for _, x in ipairs({12, p.w-13}) do
        local sign = x == 12 and 1 or -1
        for _, y in ipairs({12, p.h-13}) do
            local dy = y == 12 and 1 or -1
            local end_x = x + sign*(dy == 1 and 76 or 34)
            plate:line(x, y, end_x, y, muted)
            plate:line(x, y, x, y+dy*49, muted)
            plate:line(x, y+dy*14, x+sign*14, y, gold)
            plate:diamond(x, y, 3, 3, 0, gold)
            plate:diamond(end_x, y, 2, 2, 0, gold)
            plate:diamond(x, y+dy*49, 2, 2, 0, gold)
        end
    end
end

-- Cache each orientation independently. Resizing never restarts a cast.
local function background(p)
    if not p.sky then p.sky = stars(p.w, p.h) end
    if hidden then return p.sky end
    if p.seed ~= seed then
        p.seed, p.paused = seed, nil
        local number = string.format("%u", seed)
        p.plate = p.plate or canvas.new(p.w, p.h)
        local plate = p.plate
        plate:blit(p.sky, 0, 0, nil, "copy")
        corners(p)
        if p == tall then
            plate:blit(title, (p.w-title:size())/2, 24)
            local x = p.w/2-3*(5+#number)
            plate:text(x, 49, "Seed", gold)
            plate:text(x+30, 49, number, paper)
        else
            plate:blit(title, 31, 28)
            plate:text(p.w-62-6*#number, 31, "Seed", gold)
            plate:text(p.w-31-6*#number, 31, number, paper)
        end
        preview(p, -1, "Previous")
        preview(p, 1, "Next")
    end
    if p.paused ~= paused then
        p.paused = paused
        local y = p == tall and 598 or 357
        p.plate:blit(p.sky, 60, y, nil, "copy", 60, y, p.w-120, 16)
        controls(p)
    end
    return p.plate
end

local function select_seed(delta)
    seed = seed + delta
    draw = seal(string.format("%u", seed))
    elapsed, shift, frame, cast = 0, 0, nil, nil
end

function window.on_open()
    local text = canvas.new(78, 7)
    text:text(0, 0, "Magic Circles", paper)
    title = text:resize(156, 14)
    select_seed(0)
end

-- Use the same transform for drawing and pointer hit testing.
local function layout(f)
    local p = f.height > f.width and tall or wide
    local fit = hidden and math.max or math.min
    local scale = fit(f.width/p.w, f.height/p.h)
    local w, h = math.max(1, floor(p.w*scale)), math.max(1, floor(p.h*scale))
    return p, floor((f.width-w)/2), floor((f.height-h)/2), w, h
end

local function activate()
    cast, paused, frame = elapsed, false, nil
end

function window.on_event(e)
    if e.kind == "key_down" and not e.repeated then
        if e.key == "Escape" then return true end
        if e.key == "Left" then select_seed(-1)
        elseif e.key == "Right" then select_seed(1)
        elseif e.key == "C" then shift, frame = shift+1, nil
        elseif e.key == "H" then hidden = not hidden
        elseif e.key == "P" then paused = not paused
        elseif e.key == "Space" then activate() end
    elseif e.kind == "button_down" and e.button == 1 then
        if hidden then
            activate()
            return
        end
        local p, left, top, w, h = layout(e)
        local x, y = (e.x-left)*p.w/w-p.w/2, (e.y-top)*p.h/h
        if math.abs(math.abs(x)-p.spacing) < 60 and y > p.previews-60 and y < p.previews+80 then
            select_seed(x < 0 and -1 or 1)
        elseif x*x + (y-p.center)^2 < 166^2 then
            activate()
        end
    end
end

function window.on_draw(f, ui)
    if previous and f.tick and not paused then
        elapsed = elapsed + math.max(0, f.tick-previous)
    end
    previous = f.tick
    if f.demo and not paused then
        -- A slow redraw can cross a cast or skip several seals.
        local period = 5*hz
        if elapsed >= period then
            local remainder = elapsed%period
            select_seed(floor(elapsed/period))
            elapsed = remainder
        end
        if elapsed >= 3*hz and not cast then cast = 3*hz end
    end

    -- Reuse the uploaded layers between animation frames.
    local next_frame = floor(elapsed*fps/hz)
    if frame ~= next_frame then
        frame = next_frame
        ink, glow, halo = draw(frame/fps, shift, cast and (elapsed-cast)/hz)
    end
    local p, left, top, w, h = layout(f)
    ui.rect(0, 0, f.width, f.height, night)
    ui.image(left, top, background(p), w, h)
    local size = hidden and math.min(f.width, f.height) or floor(ink:size()*h/p.h)
    size = math.max(1, size)
    local x = floor((f.width-size)/2)
    local y = top + floor((hidden and p.h/2 or p.center)*h/p.h-size/2)
    ui.image(x, y, halo, size, size)
    ui.image(x, y, glow, size, size, floor(200 + 55*math.sin(frame/8)))
    ui.image(x, y, glow, size, size)
    ui.image(x, y, ink, size, size)
end

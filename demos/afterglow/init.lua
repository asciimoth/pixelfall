game.name = "Afterglow"
window.render_world = false

-- A local postcard press. All the expensive layers are built on an edit.
local floor, sin = math.floor, math.sin
local W, H, shore = 304, 144, 96
local ink, paper, gold = 0x151426, 0xffedc2, 0xffad60
local seed, hue, dither, paused = 17, 0, true, false
local negative, foreground, water, lake, card, heading, glint
local previous_tick, last_frame, elapsed = nil, nil, 0
local sky = {0x221944,0x3d2562,0x603273,0x99417b,0xda5379,0xff7769,0xffa661,0xffda88,0xffefb1}

local function pick(i, n)
    return rng.random_int(seed, i, n)
end

local function heavens()
    local base = canvas.new(W, shore)
    base:gradient(0, 0xffffff)
    -- Stretch a multi-octave noise field into long streaks of cirrus.
    local mist = canvas.new(76, shore)
    mist:noise(seed, 17, 4)
    mist:ramp({0, 0, 0x333333, 0xffffff, 0xffffff})
    base:blit(mist:resize(W, shore), 0, 0, 47)
    base:ramp(sky, dither)
    for i = 1, 92 do
        local x, y = pick(i, W), pick(200+i, 47)
        base:point(x, y, i%3 == 0 and paper or 0xca93bc)
        if i%18 == 0 then
            base:line(x-1, y, x+1, y, paper)
            base:line(x, y-2, x, y+2, paper)
        end
    end

    -- Cut slits in the solar disk, then print its halo underneath.
    local disk, mask = canvas.new(96, 96), canvas.new(96, 96)
    disk:gradient(0xfffee1, 0xff9958)
    mask:circle(48, 48, 29, 0xffffff)
    for y = 49, 76, 5 do
        mask:rect(0, y, 96, y > 61 and 2 or 1, 0, 0)
    end
    disk:blit(mask, 0, 0, nil, "mask")
    local glow = mask
    glow:blur(12, disk)
    glow:blur(6)
    local x = 138 + pick(302, 40)
    base:blit(glow, x, 3, 172)
    base:blit(disk, x, 3)
    for i = 0, 4 do
        local bx, by = x-12+pick(i+410, 27), 31+pick(i+430, 15)
        base:line(bx-3, by-1, bx, by+1, 0x472855)
        base:line(bx, by+1, bx+3, by-2, 0x472855)
    end
    return base
end

local function fir(layer, x, y, height, color)
    layer:line(x, y, x, y-height, color)
    -- Layer widening boughs. Leave gaps between them near the tips.
    local tip = y-height
    for j = 2, height-2 do
        local r = floor(j*0.19 + (j%4)*0.48)
        if r > 0 then
            layer:line(x-r, tip+j, x+r, tip+j, color)
        end
    end
end

local function ridge(layer, index, color, light)
    local field = canvas.new(W, 1)
    field:noise(rng.seed_word(seed, index), 64, 6, -19, 38)
    local previous = shore
    for x = 0, W-1 do
        local n = field:get(x, 0) % 256
        local valley = math.abs(x-196)/196
        local y = floor(shore + 10*index - 13 - n*(0.17-index*0.02) - valley*32)
        y = math.min(shore-1, y)
        layer:line(x, y, x, shore-1, color)
        if index < 3 and (x < 196 and y >= previous or x > 196 and y <= previous) then
            layer:line(x, y, x, y+pick(x+500*index, 3), light)
        end
        if index == 3 and x%2 == 0 then
            fir(layer, x, y+1, 3+pick(2000+x, 9), color)
        end
        previous = y
    end
end

local function cabin()
    local house = canvas.new(38, 30)
    house:rect(6, 15, 26, 13, 0x462344)
    house:rect(9, 5, 4, 9, 0x462344)
    house:line(3, 16, 19, 4, ink)
    house:line(19, 4, 34, 16, ink)
    house:line(3, 16, 34, 16, ink)
    house:flood(18, 10, ink)
    house:line(19, 3, 35, 15, gold)
    for x = 9, 26, 8 do
        house:rect(x, 19, 5, 6, 0xff9d4c)
        house:rect(x+1, 19, 3, 4, 0xffef98)
        house:line(x+2, 19, x+2, 24, 0x733448)
    end
    house:outline(ink)
    return house
end

local function banks()
    local layer = canvas.new(W, H)
    for x = 0, W-1 do
        local depth = math.min(x, W-1-x)
        local y = floor(103+depth*0.38+5*sin(x/23)+3*rng.noise2d(seed,x/6,2))
        layer:line(x, y, x, H-1, ink)
        if depth < 80 and x%8 == 0 then
            fir(layer, x, y+4, 75-floor(depth*0.81)+pick(3000+x, 23), ink)
        end
    end
    return layer
end

local function print_card()
    negative = heavens()
    ridge(negative, 1, 0xb34c72, 0xf98574)
    ridge(negative, 2, 0x68366a, 0xab5377)
    ridge(negative, 3, 0x352553, 0x352553)
    for x = 0, 152 do
        local y = math.min(95, 87 + floor((x-89)^2/290))
        negative:line(x, y, x, shore-1, ink)
        if x%7 == 0 and (x < 72 or x > 108) then
            fir(negative, x, y+1, pick(4000+x, 24)+7, ink)
        end
    end
    negative:blit(cabin(), 70, 60)
    negative:hsv(hue)
    foreground = banks()
    foreground:hsv(hue)
    water = canvas.new(W, H-shore)
    water:gradient(0xab527d, 0x301f52)
    water:hsv(hue)
    card:fill(ink)
    card:label(8, 5, heading, paper)
    card:text(222, 10, string.format("PLATE  %08d", seed), gold)
    card:rect(6, 22, W+4, H+4, paper, nil, true)
    card:blit(negative, 8, 24, nil, "copy")
    card:blit(foreground, 8, 24)
    for i = 1, #sky do card:rect(240+i*7, 178, 6, 7, sky[i]) end
    if hue ~= 0 then
        card:clip(245, 178, 67, 7)
        card:hsv(hue)
        card:clip()
    end
    glint = card:get(240+7*7, 178)
    last_frame = nil
end

local function controls()
    card:rect(8, 178, 238, 7, ink)
    card:text(8, 178, "SPACE NEXT  H HUE  D DITHER  P " .. (paused and "PLAY" or "PAUSE"), paper)
end

function window.on_open()
    local caps = text.pixel_font("caps.png", "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789?!.:", 6, 8)
    heading = text.layout("AFTERGLOW", 16, nil, caps)
    card, lake = canvas.new(320, 192), canvas.new(W, H-shore)
    print_card()
    controls()
end

-- Only this narrow canvas changes while the water is moving. Each scanline
-- samples progressively higher on the negative, with its own wave offset.
local function reflect(t)
    lake:blit(water, 0, 0, nil, "copy")
    for row = 0, H-shore-1 do
        local shift = floor((1+row/8)*sin(row*2.7+t*0.4+sin(row+t/8)))
        lake:blit(negative, shift, row, 200-row*3, "over", 0, shore-1-row, W, 1)
        if row%3 == 1 then
            local x = pick(5000+row, W)+shift
            lake:line(x, row, x+pick(5100+row, 27), row, glint)
        end
    end
    lake:blit(foreground, 0, -shore)
    last_frame = t
end

function window.on_event(e)
    if e.kind ~= "key_down" or e.repeated then return end
    if e.key == "Escape" then return true end
    if e.key == "Space" then seed = (seed+1)%100000000
    elseif e.key == "H" then hue = (hue+45)%360
    elseif e.key == "D" then dither = not dither
    elseif e.key == "P" then
        paused = not paused
        controls()
        return
    else return end
    print_card()
    controls()
end

function window.on_draw(f, ui)
    -- Keep the wave phase through pauses, including edits made while paused.
    if previous_tick and f.tick and not paused then
        elapsed = elapsed + math.max(0, f.tick-previous_tick)
    end
    previous_tick = f.tick
    local t = floor(elapsed/5)
    if t ~= last_frame then reflect(t) end
    local scale = math.min(f.width/320, f.height/192)
    local w, h = floor(320*scale), floor(192*scale)
    ui.rect(0, 0, f.width, f.height, ink)
    local x, y = floor((f.width-w)/2), floor((f.height-h)/2)
    ui.image(x, y, card, w, h)
    local left, top = floor(8*w/320 + 0.5), floor((24+shore)*h/192 + 0.5)
    ui.image(x+left, y+top, lake, w-2*left, h-top-floor(24*h/192 + 0.5))
end

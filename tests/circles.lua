-- Capture the sharp foreground above the glow. The demo reuses its canvases,
-- so snapshot the pixels before advancing the clock or changing the seed.
local ink, backdrop, size, center
local ui = {
    rect = function() backdrop = nil end,
    image = function(_, y, canvas, w, h)
        assert(w > 0 and h > 0)
        backdrop = backdrop or canvas
        size, center = w, y+h/2
        ink = canvas
    end,
}
local function draw(tick, demo, w, h)
    window.on_draw({width=w or 640, height=h or 384, tick=tick, demo=demo}, ui)
    return ink:rgba()
end
local function key(name)
    window.on_event{kind="key_down", key=name}
end

-- Keep only the alpha byte so color changes cannot masquerade as new geometry.
local function shape(rgba)
    return (rgba:gsub("...(.)", "%1"))
end

-- The displaced center and the largest satellite break rotational symmetry.
-- Check that variable spacing leaves the seals readable at every rotation.
local layout = require("layout")
for seed = 0, 255 do
    local plan = layout(seed)
    local nodes = plan.nodes
    assert(plan.offset > 0)
    for i, node in ipairs(nodes) do
        assert(node.r-node.size > plan.core+plan.offset)
        assert(node.r+node.size < 115)
        if i > 1 then assert(node.size < nodes[1].size) end
        if node.sweep then
            local next_node = nodes[i%#nodes+1]
            local gap = (next_node.angle-node.angle)%(2*math.pi)
            assert(node.sweep > 0 and node.sweep < gap)
            assert(next_node.r*math.sin(gap-node.sweep) > next_node.size+7)
        end
        for j = 1, i-1 do
            local other = nodes[j]
            local dx = node.r*math.cos(node.angle) - other.r*math.cos(other.angle)
            local dy = node.r*math.sin(node.angle) - other.r*math.sin(other.angle)
            assert(dx*dx+dy*dy > (node.size+other.size+2)^2)
        end
    end
    for _, band in ipairs(plan.bands) do
        if band.seal then
            local clearance = (117+band.seal)*math.sin(band.start-band.marker)
            assert(band.seal < clearance)
        else
            assert(band.width > 0 and band.width+1 < 138*math.sin(band.start-band.marker))
        end
    end
end

local seal = require("seal")
local first = draw(0)
assert(first == seal("18446744073709551615")(0, 0):rgba())
key("Right")
local zero = draw(0)
assert(shape(zero) ~= shape(first) and zero == seal("0")(0, 0):rgba())
key("Left")
assert(draw(0) == first)
assert(draw(60) ~= first)

-- Browse while paused. The left preview in a square window sits below the
-- top letterbox. Returning to the seed restores the initial pose and colors.
key("P")
window.on_event{kind="button_down", button=1, x=88, y=306, width=640, height=640}
local prior = draw(120)
assert(prior == seal("18446744073709551614")(0, 0):rgba() and prior == draw(180))
key("C")
local colored = draw(180)
assert(colored ~= prior and shape(colored) == shape(prior))
key("Right")
assert(draw(180) == first)
key("Space")
local casting = draw(180)
assert(casting ~= first)
assert(draw(180, false, 480, 900) == casting)
assert(size > 430 and math.abs(center-340) <= 1)
assert(draw(300) == seal("18446744073709551615")(2, 0):rgba())

-- The portrait previews sit below the seal. A click in the letterbox
-- leaves the animation alone. The right preview wraps the seed to zero.
window.on_event{kind="button_down", button=1, x=353, y=870, width=480, height=900}
assert(draw(300) == seal("18446744073709551615")(2, 0):rgba())
window.on_event{kind="button_down", button=1, x=353, y=638, width=480, height=900}
assert(draw(300, false, 480, 900) == zero)
local panel = backdrop:rgba()
key("P")
assert(draw(300, false, 480, 900) == zero and backdrop:rgba() ~= panel)
key("H")
assert(draw(300, false, 480, 900) == zero and size == 480 and center == 450)
key("H")
key("P")
assert(draw(300, false, 480, 900) == zero and backdrop:rgba() == panel)
assert(draw(300, false, 1, 1) == zero)

-- Automatic play casts at three seconds and advances at five, even if
-- no frame was drawn on either boundary.
assert(draw(300, true) == zero)
assert(draw(480, true) == seal("0")(3, 0, 0):rgba())
assert(draw(600, true) == seal("1")(0, 0):rgba())
assert(draw(1410, true) == seal("3")(3.5, 0, 0.5):rgba())

local Format, Field = package.loaded.format, package.loaded.field

-- Span offsets count UTF-8 bytes in the displayed text. The draft keeps the
-- same markers used for network messages, including escaped literals.
local source = "猫 **bold *é*** __á__ ~~old~~"
local plain, spans = Format.parse(source)
assert(plain == "猫 bold é á old" and #spans == 4)
local function check(s, span, style, expected)
    assert(span.style == style and s:sub(span.first + 1, span.last) == expected)
end
check(plain, spans[1], "italic", "é")
check(plain, spans[2], "bold", "bold é")
check(plain, spans[3], "underline", "á")
check(plain, spans[4], "strike", "old")
local draft, preview = Format.parse(source, true)
assert(draft == source and #preview == 4)
check(draft, preview[2], "bold", "bold *é*")
check(draft, preview[3], "underline", "á")

for _, literal in ipairs({"<b>&</b>", "left_to_right", "2 * 3 * 4", "**oops", "****", "~~"}) do
    local result, styles = Format.parse(literal)
    assert(result == literal and #styles == 0)
end
assert(Format.parse([[\**raw\** and \*stars\*]]) == "**raw** and *stars*")
assert(Format.parse("_also italic_") == "also italic")

local alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789?!.:"
assert(not pcall(game.font, "symbols.ttf"))
assert(not pcall(game.pixel_font, "caps.png", alphabet, 6, 8))

local function fonts()
    for _, path in ipairs({"missing", "init.lua", "../chat/symbols.ttf", "/symbols.ttf", "caps.png"}) do
        assert(not pcall(game.font, path))
    end
    assert(not pcall(game.font, "symbols.ttf", "missing"))
    assert(not pcall(game.font, "symbols.ttf", "init.lua"))
    assert(not pcall(game.font, "symbols.ttf\0"))
    assert(not pcall(game.font))
    assert(not pcall(game.pixel_font, "symbols.ttf", "A", 6, 8))
    assert(not pcall(game.pixel_font, "../chat/caps.png", "A", 6, 8))
    for _, glyphs in ipairs({"", "aa", "猫猫", "a\0", "\255", "a\n", alphabet .. "z"}) do
        assert(not pcall(game.pixel_font, "caps.png", glyphs, 6, 8))
    end
    for _, width in ipairs({-1, 0, 1.5, 7, 60}) do
        assert(not pcall(game.pixel_font, "caps.png", alphabet, width, 8))
    end

    local icon = game.layout(utf8.char(0xe000), 24, nil, game.font("symbols.ttf"))
    local face = game.pixel_font("caps.png", "é猫?", 6, 8)
    assert(not pcall(game.layout, "é", 9, nil, face))
    assert(not pcall(game.layout, "é", 8, nil, icon))
    local grid = game.layout("é猫!", nil, nil, face)
    local scaled = game.layout("猫\n\né", 16, nil, face, {{style="underline"}})
    local wrapped = game.layout("猫猫猫", 8, 12, face)
    face = nil
    collectgarbage()
    collectgarbage()
    assert(icon:size() == 24)
    local w, h = grid:size()
    assert(w == 18 and h == 8)
    assert(grid:move(0, "next") == 2 and grid:caret(2) == 6 and grid:hit(7, 3) == 2)
    assert(grid:selection(2, 5)[1].width == 6)
    w, h = scaled:size()
    assert(w == 12 and h == 48)
    w, h = wrapped:size()
    assert(w == 12 and h == 16)
end

return function()
    fonts()
    local large = Field.new(6000, "Notes")
    local text = string.rep("猫", 2000)
    assert(large:edit(text, #text, #text))
    local box = Field.new(10, "Name", Format.draft)
    box:focus(true)
    -- An untouched sibling also receives the first click in this field.
    local sibling = Field.new(10, "Other")
    sibling:bounds(0, 40, 240, 32)
    sibling:event{kind="button_down", button=1, clicks=1, x=12, y=12}
    assert(box.focused and game.text_input)
    sibling:focus(true)
    assert(not box.focused and sibling.focused and game.text_input)
    box:focus(true)
    assert(box:edit("世界", 6, 0))
    assert(Format.toggle(box, "**"))
    assert(box.text == "**世界**" and box.anchor == 8 and box.caret == 2)
    assert(not Format.toggle(box, "~~") and box.text == "**世界**")
    box:event{kind="key_down", key="Z", ctrl=true}
    assert(box.text == "世界" and box.anchor == 6 and box.caret == 0)
    box:event{kind="key_down", key="Y", ctrl=true}
    assert(Format.toggle(box, "**") and box.text == "世界")
    assert(box:edit("é", 2, 0))
    assert(Format.toggle(box, "**") and Format.toggle(box, "*"))
    assert(box.text == "***é***" and box.anchor == 5 and box.caret == 3)
    assert(Format.toggle(box, "**"))
    assert(box.text == "*é*" and box.anchor == 3 and box.caret == 1)
    assert(Format.toggle(box, "*") and box.text == "é")
    box:reset()
    assert(box:event{kind="text", text="猫猫猫é"} == "truncated")
    assert(box.text == "猫猫猫" and box.caret == 9)
    game.window.clipboard = function() return "é" end
    assert(box:event{kind="key_down", key="V", ctrl=true} == "truncated")
    assert(box.text == "猫猫猫" and #box.undo == 1)
    assert(not box:event{kind="text", text="!"} and box.text == "猫猫猫!")
    box:reset()
    assert(Format.toggle(box, "__") and box.text == "____" and box.caret == 2)
    box:event{kind="text", text="é"}
    assert(Format.toggle(box, "__") and box.caret == #box.text)
    box:event{kind="text", text="!"}
    assert(box.text == "__é__!")
    local layout = Format.draft(box.text, 13)
    assert(layout:move(2, "next") == 4)
    local wrapped = game.layout(plain, 14, 24, nil, spans)
    assert(#wrapped:selection(0, #plain) > 1)
    -- At a soft wrap in right-to-left text, moving back across the line
    -- boundary must advance by a whole grapheme, even on one-glyph lines.
    local rtl = game.layout("שָל", 14, 1)
    local split = rtl:move(0, "next")
    assert(split == #"שָ" and rtl:move(0, "left") == split)
    assert(rtl:move(split, "right") == 0 and rtl:move(0, "right") == 0)
    box:focus(false)
end

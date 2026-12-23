-- A single-line editor. Positions count UTF-8 bytes before the caret, so
-- text:sub(first + 1, last) is exactly the selected text.
local Field = {}
Field.__index = Field
local focused

function Field.new(limit, hint, shape)
    assert(limit >= 1 and limit < math.huge and limit == math.floor(limit))
    local field = setmetatable({limit = limit, hint = hint, shape = shape or game.layout}, Field)
    field.focused = false
    field:reset()
    return field
end

function Field:reset()
    self.text, self.anchor, self.caret = "", 0, 0
    self.undo, self.redo = {}, {}
    self.preedit, self.dragging, self.scroll = nil, false, 0
end

function Field:bounds(x, y, width, height)
    self.x, self.y, self.width, self.height = x, y, width, height
end

function Field:contains(x, y)
    return x >= self.x and x < self.x + self.width and
           y >= self.y and y < self.y + self.height
end

function Field:focus(active)
    if active == self.focused then return end
    -- Revoke the old owner before focusing a second field, in either event order.
    if active and focused then focused:focus(false) end
    if game.text_input ~= active then game.text_input = active end
    focused = active and self or nil
    self.focused = active
    self.preedit, self.dragging = nil, false
end

local function layout(field, text)
    if field.shaped ~= text then
        field.layout = field.shape(text, 13)
        field.shaped = text
    end
    return field.layout
end

local function move(field, pos, extend)
    field.caret = pos
    if not extend then field.anchor = pos end
end

local function remember(stack, field)
    stack[#stack + 1] = {text = field.text, anchor = field.anchor, caret = field.caret}
    if #stack > 64 then table.remove(stack, 1) end
end

local function restore(field, source, destination)
    local old = table.remove(source)
    if not old then return end
    remember(destination, field)
    field.text, field.anchor, field.caret = old.text, old.anchor, old.caret
end

local function selection(field)
    return math.min(field.anchor, field.caret), math.max(field.anchor, field.caret)
end

-- Programmatic edits, such as wrapping a selection, take one undo step.
function Field:edit(text, anchor, caret)
    if #text > self.limit or self.preedit then return false end
    remember(self.undo, self)
    self.redo = {}
    self.text, self.anchor, self.caret = text, anchor, caret
    return true
end

local function replace(field, first, last, insert)
    if first == last and insert == "" then return end
    local pos = first + #insert
    field:edit(field.text:sub(1, first) .. insert .. field.text:sub(last + 1), pos, pos)
end

-- Keep combining marks and joined emoji with their base when truncating a paste.
local function prefix(text, bytes)
    if #text <= bytes then return text end
    for first, last in utf8.grapheme_indices(text) do
        if last > bytes then return text:sub(1, first - 1) end
    end
end

-- Replace C0/C1 controls and Unicode line and paragraph separators. The broader
-- %c pattern would also remove the zero-width joiner used in emoji.
local breaks = "[\1-\31\127-" .. utf8.char(0x9f, 0x2028, 0x2029) .. "]+"
function Field.single_line(text)
    return (utf8.gsub(text, breaks, " "))
end

local function insert(field, text)
    if not game.valid_utf8(text) then return end
    local first, last = selection(field)
    local line = Field.single_line(text)
    local accepted = prefix(line, field.limit - #field.text + last - first)
    if accepted ~= "" then replace(field, first, last, accepted) end
    if accepted ~= line then return "truncated" end
end

local function copy(text)
    game.window.clipboard = text
end

local function paste()
    return game.window.clipboard
end

local function shortcut(field, key, shift)
    local first, last = selection(field)
    if key == "A" then
        field.anchor, field.caret = 0, #field.text
    elseif key == "C" or key == "X" then
        if first == last then return end
        local copied = pcall(copy, field.text:sub(first + 1, last))
        if copied and key == "X" then replace(field, first, last, "") end
    elseif key == "V" then
        local ok, text = pcall(paste)
        if ok then return insert(field, text) end
    elseif key == "Y" or (key == "Z" and shift) then
        restore(field, field.redo, field.undo)
    elseif key == "Z" then
        restore(field, field.undo, field.redo)
    end
end

local function key_down(field, e)
    local key = e.key
    local modified = (e.ctrl or e.gui) and not e.alt
    local first, last = selection(field)
    if key == "Return" or key == "Keypad Enter" then
        if not e.repeated then return "submit" end
    elseif key == "Home" or key == "End" then
        move(field, key == "Home" and 0 or #field.text, e.shift)
    elseif key == "Left" or key == "Right" then
        local left = key == "Left"
        if first ~= last and not e.shift and not modified then
            local shaped = layout(field, field.text)
            local start_left = shaped:caret(first) <= shaped:caret(last)
            move(field, left == start_left and first or last)
        else
            local direction = left and "left" or "right"
            if modified then direction = left and "word_start" or "word_end" end
            move(field, layout(field, field.text):move(field.caret, direction), e.shift)
        end
    elseif key == "Backspace" or key == "Delete" then
        if first == last then
            local shaped = layout(field, field.text)
            if key == "Backspace" then
                first = shaped:move(first, modified and "word_start" or "previous")
            else
                last = shaped:move(last, modified and "word_end" or "next")
            end
        end
        replace(field, first, last, "")
    elseif modified and not e.repeated then
        return shortcut(field, key, e.shift)
    end
end

local function pointer(field, e)
    local shaped = layout(field, field.text)
    local pos = shaped:hit(math.floor(e.x - field.x - 8 + field.scroll), 0)
    if e.clicks and e.clicks >= 3 then
        field.anchor, field.caret = 0, #field.text
    elseif e.clicks == 2 then
        field.anchor = shaped:move(shaped:move(pos, "next"), "word_start")
        field.caret = shaped:move(field.anchor, "word_end")
    else
        move(field, pos, e.shift or field.dragging)
    end
    field.dragging = true
end

-- SDL counts code points. Layouts count bytes from zero. A truncated preedit
-- can put the requested position past the end of the visible text.
local function byte_index(text, count)
    if count < 0 then return #text end
    local pos = utf8.offset(text, count + 1)
    return pos and pos - 1 or #text
end

local function compose(field, edit)
    if edit.text == "" then return end
    local first, last = selection(field)
    local text = prefix(edit.text, field.limit)
    local start = first + byte_index(text, edit.start)
    local finish = start
    if edit.start >= 0 and edit.length > 0 then
        finish = first + byte_index(text, edit.start + edit.length)
    end
    local visible = field.text:sub(1, first) .. text .. field.text:sub(last + 1)
    return {text = visible, caret = start, finish = finish, first = first, last = first + #text}
end

function Field:event(e)
    if e.kind == "blur" then
        self.dragging, self.preedit = false, nil
    elseif e.kind == "button_down" and e.button == 1 then
        self:focus(self:contains(e.x, e.y))
        if self.focused then
            if self.preedit then game.window.clear_composition() end
            self.preedit = nil
            pointer(self, e)
        end
    elseif e.kind == "button_up" and e.button == 1 then
        self.dragging = false
    elseif e.kind == "motion" and self.dragging then
        pointer(self, e)
    elseif self.focused then
        if e.kind == "text" then
            self.preedit = nil
            return insert(self, e.text)
        elseif e.kind == "text_editing" then
            self.preedit = compose(self, e)
        elseif e.kind == "key_down" then
            self.blink = e.time_ms
            if self.preedit then
                if e.key == "Escape" then
                    game.window.clear_composition()
                    self.preedit = nil
                end
            else
                return key_down(self, e)
            end
        end
    end
end

local function display(field)
    local edit = field.preedit
    if edit then
        return layout(field, edit.text), edit.caret, edit.caret, edit.finish, edit.first, edit.last
    end
    return layout(field, field.text), field.caret, selection(field)
end

function Field:draw(f, ui, enabled)
    local active = self.focused and f.focused and enabled
    local x, width = self.x + 8, self.width - 16
    local shaped, caret, first, last, pre_start, pre_end = display(self)
    local cx, cy, ch = shaped:caret(caret)
    local y = self.y + math.floor((self.height - ch) / 2)
    local rightmost = math.max(0, shaped:size() - width + 1)
    self.scroll = math.max(0, math.min(self.scroll, cx, rightmost), cx - width + 1)
    local origin = x - self.scroll
    ui.rect(self.x, self.y, self.width, self.height, 0x17283e)
    if active then ui.rect(self.x, self.y, self.width, self.height, 0x49887e, true) end
    ui.push_clip(x, self.y, width, self.height)
    if active and first ~= last then
        ui.highlight(origin, y, shaped, first, last, 0x335c89)
    end
    if not enabled then
        ui.text(x, self.y + 12, "Input unavailable", 0xa6b8cf)
    elseif self.shaped == "" then
        self.placeholder = self.placeholder or self.shape(self.hint, 13)
        ui.label(x + 4, y, self.placeholder, 0xa6b8cf)
    else
        ui.label(origin, y, shaped, 0xf1f5fc)
    end
    if active then
        if pre_start then
            ui.highlight(origin, y, shaped, pre_start, pre_end, 0x7ae8c8, true)
        end
        if self.preedit or (f.time_ms - (self.blink or 0)) % 1000 < 550 then
            ui.rect(origin + cx, y + cy, 1, ch, 0x7ae8c8)
        end
        game.window.text_area(x, self.y, width, self.height, cx - self.scroll)
    end
    ui.pop_clip()
end

return Field

game.name = "Chat"
window.render_world = false
window.ime_ui = "composition"

local request, transcript = "chat.submit", "chat.history"
local max_line, max_history = 120, 24
local Field = require("field")
local Format = require("format")
local field = Field.new(max_line, "Type a message", Format.draft)
local ready, warning = false, nil
local tools = {
    {key = "B", mark = "**", style = "bold", label = "Bold"},
    {key = "I", mark = "*", style = "italic", label = "Italic"},
    {key = "U", mark = "__", style = "underline", label = "Underline"},
    {key = "X", shift = true, mark = "~~", style = "strike", label = "Strike"},
}

function game.on_role(role)
    window.title = "Chat (" .. role .. ")"
    if role ~= "host" then return end

    local received = {}
    local function append(line)
        received[#received + 1] = line
        if #received > max_history then table.remove(received, 1) end
    end

    function game.on_player_join(slot)
        if slot > 0 then append({notice = true, slot = slot, text = "Peer " .. slot .. " joined"}) end
    end

    function game.on_player_leave(slot)
        if slot > 0 then append({notice = true, slot = slot, text = "Peer " .. slot .. " left"}) end
    end

    -- Use the slot supplied by the engine. The request contains only text.
    net.on_message[request] = function(slot, message)
        if type(message) ~= "string" or #message > max_line or not text.valid_utf8(message) then return end
        if Field.single_line(message) ~= message then return end
        message = utf8.match(message, "^%s*(.-)%s*$")
        if message ~= "" then append({slot = slot, text = message}) end
    end

    function game.on_tick()
        if #received == 0 then return end
        local history = net.topic[transcript] or {}
        for _, line in ipairs(received) do history[#history + 1] = line end
        while #history > max_history do table.remove(history, 1) end
        net.topic[transcript] = history
        received = {}
    end
end

local bubble, heading
function window.on_open()
    local symbols = text.font("symbols.ttf")
    local caps = text.pixel_font("caps.png", "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789?!.:", 6, 8)
    bubble = text.layout(utf8.char(0xe000), 24, nil, symbols)
    heading = text.layout("ROOM CHAT", 16, nil, caps)
    for _, tool in ipairs(tools) do
        local modifiers = tool.shift and "Ctrl+Shift+" or "Ctrl+"
        local hint = text.template("{key}   {mark}{label}{mark}", tool)
        tool.hint = text.layout(modifiers .. hint, 12)
        local _, height = tool.hint:size()
        tool.hint_y = -25 + math.floor((21 - height) / 2)
    end
end

local panel_w, panel_h
local function bounds(f)
    if panel_w == f.width and panel_h == f.height then return end
    panel_w, panel_h = f.width, f.height
    field:bounds(16, f.height - 61, f.width - 32, 32)
    local right = f.width - 16
    for i = #tools, 1, -1 do
        local tool = tools[i]
        local label = f.width >= 560 and tool.label or tool.label:sub(1, 1)
        if label ~= tool.text then
            tool.text = label
            tool.layout = text.layout(label, 12, nil, nil, {{style = tool.style}})
            tool.w, tool.h = tool.layout:size()
            tool.width = math.max(26, tool.w + 16)
        end
        tool.x = right - tool.width
        tool.left = tool.x + math.floor((tool.width - tool.w) / 2)
        tool.top = f.height - 25 + math.floor((21 - tool.h) / 2)
        right = tool.x - 4
    end
end

local function hovered(f)
    if not ready or field.preedit or f.y < f.height - 25 or f.y >= f.height - 4 then return end
    for _, tool in ipairs(tools) do
        if f.x >= tool.x and f.x < tool.x + tool.width then return tool end
    end
end

local function action(e)
    if e.kind == "button_down" and e.button == 1 then return hovered(e) end
    if e.kind ~= "key_down" or not field.focused or field.preedit or e.alt
        or not (e.ctrl or e.gui) then return end
    for _, tool in ipairs(tools) do
        if e.key == tool.key and e.shift == (tool.shift or false) then return tool end
    end
end

function window.on_event(e)
    if e.kind == "key_down" and e.key == "Escape" and not e.repeated and not field.preedit then
        return true
    end
    bounds(e)
    if ready ~= e.editable then
        ready = e.editable
        field:focus(ready)
    end
    if not ready then return end
    local tool = action(e)
    if tool then
        if not e.repeated then
            field:focus(true)
            warning = nil
            if not Format.toggle(field, tool.mark) then warning = "Formatting needs more room." end
        end
        return
    end
    if e.kind == "key_down" or e.kind == "text" then warning = nil end
    if e.kind == "key_down" and e.key == "Tab" and not e.repeated then
        field:focus(not field.focused)
        return
    end
    local result = field:event(e)
    if result == "truncated" then
        warning = "Message limit reached."
    elseif result == "submit" then
        -- Keep the draft if a stalled session fills the input batch.
        if utf8.find(field.text, "%S") and not pcall(net.send_host, request, field.text) then
            warning = "Queue full. Enter to retry."
        else
            field:reset()
        end
    end
end

-- Reuse the decoded transcript and positioned rows until data or geometry changes.
local read_history = net.topic_reader(transcript)
local cached, rows = {}, {}
local wrap, panel_bottom, viewer
local function arrange(history, slot, width, bottom)
    if width ~= wrap then cached = {} end
    wrap, panel_bottom, viewer = width, bottom, slot
    local visible = {}
    rows = {}
    local current = true
    for i = history and #history or 0, 1, -1 do
        local line = history[i]
        local label
        -- Earlier messages from this slot belong to a previous connection.
        if line.notice and line.slot == slot then current = false end
        local own = current and line.slot == slot
        if not line.notice then
            label = line.slot == 0 and "Host" or "Peer " .. line.slot
            if own then label = label .. " (you)" end
        end
        local layout = visible[line.text] or cached[line.text]
        if not layout then
            local plain, spans = Format.parse(line.text)
            layout = text.layout(plain, 13, width, nil, spans)
        end
        local _, height = layout:size()
        bottom = bottom - height - (label and 23 or 4)
        if #rows > 0 and bottom < 62 then break end
        visible[line.text] = layout
        rows[#rows + 1] = {label = label, text = layout, height = height, own = own}
    end
    cached = visible
    local y = 62
    for i = #rows, 1, -1 do
        local row = rows[i]
        row.y = y + (row.label and 13 or 0)
        y = row.y + row.height + (row.label and 10 or 4)
    end
end

local function draw_history(f, ui)
    local history, changed = read_history()
    local width, bottom = f.width - 48, f.height - 76
    if changed or width ~= wrap or bottom ~= panel_bottom or viewer ~= f.slot then
        arrange(history, f.slot, width, bottom)
    end
    if #rows == 0 then
        ui.text(24, 62, "No messages yet", 0xa6b8cf)
        return
    end
    ui.push_clip(0, 54, f.width, math.max(0, f.height - 130))
    for i = #rows, 1, -1 do
        local row = rows[i]
        if row.label then
            ui.text(24, row.y - 13, row.label, row.own and 0x7ae8c8 or 0xb9ceff)
        end
        ui.label(24, row.y, row.text, row.label and 0xf1f5fc or 0xa6b8cf)
    end
    ui.pop_clip()
end

function window.on_draw(f, ui)
    local w, h = f.width, f.height
    ui.rect(0, 0, w, h, 0x0c1524)
    ui.rect(0, 0, w, 43, 0x17283e)
    ui.label(24, 9, bubble, 0x7ae8c8)
    ui.label(56, 7, heading, 0xf1f5fc)
    local status = f.mode
    if f.connecting then
        status = "Connecting..."
    elseif f.slot > 0 then
        status = "Peer " .. f.slot
    end
    ui.text(56, 26, status, 0x7ae8c8)

    draw_history(f, ui)
    bounds(f)
    local hover = hovered(f)
    local typing = ready and field:contains(f.x, f.y)
    window.cursor = hover and "pointer" or typing and "text" or "default"
    field:draw(f, ui, ready)
    local hint = "Esc Exit"
    if ready then
        if #field.text > 0 then
            local count = #field.text .. " / " .. max_line .. " bytes"
            ui.text(w - 24 - #count * 8, 18, count, #field.text == max_line and 0xffcc80 or 0xa6b8cf)
        end
        for _, tool in ipairs(tools) do
            local over = hover == tool
            ui.rect(tool.x, h - 25, tool.width, 21, over and 0x28514e or 0x17283e)
            ui.label(tool.left, tool.top, tool.layout, over and 0x7ae8c8 or 0xb9ceff)
        end
        if warning then
            ui.text(24, h - 18, warning, 0xffcc80)
            return
        elseif hover then
            ui.label(24, h + hover.hint_y, hover.hint, 0xa6b8cf)
            return
        elseif not field.focused then hint = "Tab Focus chat   Esc Exit"
        elseif tools[1].x >= 368 then hint = "Enter Send   Ctrl+A Select all   Esc Exit"
        else hint = "Enter Send   Esc Exit" end
    end
    ui.text(24, h - 18, hint, 0xa6b8cf)
end

-- A small set of paired delimiters. Only the chat demo interprets them.
local Format = {}
local styles = {
    ["**"] = "bold", ["*"] = "italic", ["_"] = "italic",
    ["__"] = "underline", ["~~"] = "strike",
}

-- Pair inside out, leaving unmatched delimiters in the original string.
-- All syntax bytes are ASCII, so positions are also UTF-8 boundaries.
local function scan(text)
    local tokens, stack = {}, {}
    local i = 1
    while i <= #text do
        i = text:find("[*_~\\]", i)
        if not i then break end
        local char = text:sub(i, i)
        local pair = text:sub(i, i + 1)
        local top = stack[#stack]
        if char == "\\" and text:sub(i + 1, i + 1):find("[*_~\\]") then
            tokens[#tokens + 1] = {pos = i, mark = "\\"}
            local escaped = text:sub(i + 1, i + 1)
            i = i + 2
            while escaped ~= "\\" and text:sub(i, i) == escaped do i = i + 1 end
        elseif styles[char] or styles[pair] then
            local prev = text:sub(i - 1, i - 1)
            local mark = styles[pair] and pair or char
            -- A final *** can close an italic span inside a bold span.
            local close = top and (top.mark == char or top.mark == pair)
                and i > top.pos + #top.mark and not prev:find("%s")
            if close then mark = top.mark end
            local next_char = text:sub(i + #mark, i + #mark)
            local token = {mark = mark, pos = i}
            local literal = (mark == "_" and prev:find("%w") and next_char:find("%w"))
                or (mark == "*" and prev:find("%d") and next_char:find("%d"))
            if not literal then
                if close then
                    top.close, token.open = i, top
                    stack[#stack] = nil
                elseif next_char ~= "" and not next_char:find("%s") then
                    stack[#stack + 1] = token
                end
                tokens[#tokens + 1] = token
            end
            i = i + #mark
        else
            i = i + 1
        end
    end
    return tokens
end

-- Keep the source byte offsets while editing. In the transcript, omit just
-- the paired markers and escape backslashes, measuring spans after removal.
function Format.parse(text, draft)
    local out, spans, start = "", {}, 1
    for _, token in ipairs(scan(text)) do
        if token.open or token.close or token.mark == "\\" then
            out = out .. text:sub(start, token.pos - 1)
            if token.open then
                spans[#spans + 1] = {
                    style = styles[token.mark], first = token.open.first, last = #out,
                }
            end
            if draft then out = out .. token.mark end
            token.first = #out
            start = token.pos + #token.mark
        end
    end
    return out .. text:sub(start), spans
end

function Format.draft(value, size)
    local _, spans = Format.parse(value, true)
    return text.layout(value, size, nil, nil, spans)
end

-- Wrap the selection, or put the caret inside a new pair. Reapplying the
-- same style removes a matching pair without losing the selection direction.
function Format.toggle(field, mark)
    local text, anchor, caret = field.text, field.anchor, field.caret
    local first, last = math.min(anchor, caret), math.max(anchor, caret)
    -- Keep spaces outside the pair so a selection ending in a space still formats.
    while first < last and text:sub(first + 1, first + 1) == " " do first = first + 1 end
    while last > first and text:sub(last, last) == " " do last = last - 1 end
    local n = #mark
    local function edit(left, right, middle, pair, inset)
        local result = text:sub(1, left) .. pair .. middle .. pair .. text:sub(right + 1)
        local start = left + #pair
        local a, b = start + (inset or 0), start + #middle - (inset or 0)
        if caret < anchor then a, b = b, a end
        return field:edit(result, a, b)
    end
    -- Closing tokens arrive inside out. Walk across any other pairs around
    -- the same selection, so removing bold from ***word*** keeps *word*.
    local from, to = first, last
    for _, token in ipairs(scan(text)) do
        if token.open then
            local len = #token.mark
            local left, right = token.open.pos - 1, token.pos - 1 + len
            if token.mark == mark and first == last and last == right - n then
                field.anchor, field.caret = right, right
                return true
            end
            if token.mark == mark and first == left and last == right then
                return edit(left, right, text:sub(left + n + 1, right - n), "")
            end
            if from == left + len and to == right - len then
                if token.mark == mark then
                    return edit(left, right, text:sub(from + 1, to), "", first - from)
                end
                from, to = left, right
            end
        end
    end
    if first == last and first >= n and text:sub(first - n + 1, last + n) == mark .. mark then
        return edit(first - n, last + n, "", "")
    end
    return edit(first, last, text:sub(first + 1, last), mark)
end

return Format

-- Shared by the built-in screen and custom games. Hit boxes live exactly
-- until the next draw. Menu draws are driven by input and lobby changes.
local ink, paper, muted, mint = 0x101925, 0xedf6fc, 0x99aec6, 0x72efcd
local function inside(f, b)
    return f.x >= b.x and f.x < b.x+b.w and f.y >= b.y and f.y < b.y+b.h
end

local function fit(label, width)
    local count = math.floor(width/8)
    if #label <= count then return label end
    if count <= 3 then return string.rep(".",count) end
    return label:sub(1,count-3).."..."
end

local function button_group()
    local items, f, ui = {}
    local buttons = {}
    function buttons.begin(frame, draw)
        items, f, ui, buttons.cursor = {}, frame, draw, "default"
    end
    local function target(x, y, w, h, action, cursor)
        local b = {x=x, y=y, w=w, h=h, action=action}
        items[#items+1] = b
        local over = inside(f, b)
        if over then buttons.cursor = cursor end
        return over
    end
    function buttons.add(x, y, w, h, label, action, accent)
        local over = target(x,y,w,h,action,"pointer")
        label = fit(label,w)
        ui.rect(x, y, w, h, over and paper or accent or 0x30425b)
        if h >= 16 then ui.rect(x, y+h-2, w, 2, (accent or over) and 0x536680 or 0x203148) end
        ui.text(x+math.floor((w-#label*8)/2), y+math.floor((h-8)/2)-1,
                label, (accent or over) and ink or paper)
    end
    function buttons.click(e)
        if e.kind ~= "button_down" or e.button ~= 1 then return false end
        for _, b in ipairs(items) do
            if inside(e, b) then b.action(); return true end
        end
        return false
    end
    return buttons, target
end

function menu.buttons()
    return (button_group())
end

local function roster(ui, buttons, s, x, y, w, accent, admin, mode, compact)
    local h = compact and 18 or 20
    for i=0,menu.capacity-1 do
        local role = s.roles[i]
        ui.rect(x,y,w,h,role and 0x203148 or 0x192638)
        local who = i == 0 and "Host" or "Peer "..i
        if i == s.slot then who = who.." / You" end
        local label_y = y+h/2-4
        ui.rect(x,y,2,h,i == s.slot and accent or 0x30425b)
        ui.text(x+10,label_y,role and who or "Open",role and paper or 0x8196af)
        if role then
            local status = s.playing and role or "ready"
            local compatible = not s.host or menu.supports(i,mode or s.mode)
            if not compatible then status = "unsupported mode" end
            ui.text(x+116,label_y,status,compatible and accent or 0xff958a)
            if s.host and i > 0 then
                if admin and role ~= "player" and compatible then
                    buttons.add(x+w-180,y,56,h,"Play",function() menu.assign(i,"player") end)
                    if role == "waiting" then
                        buttons.add(x+w-120,y,60,h,"Watch",function() menu.assign(i,"spectator") end)
                    end
                end
                buttons.add(x+w-56,y,56,h,"Kick",function() menu.kick(i) end)
            end
        end
        y = y+h+2
    end
end

-- The widgets own focus and drafts. Only publish validated, complete values.
local limits = {seed=20, address=15, port=5}
local function ipv4(value)
    if not value:match("^%d+%.%d+%.%d+%.%d+$") then return false end
    for part in value:gmatch("%d+") do
        if #part > 3 or tonumber(part) > 255 or part:match("^0%d") then return false end
    end
    return true
end

function menu.fields(showSeed)
    local s = menu.info()
    local values = {address=s.address, port=tostring(s.port)}
    local fields, draft = {}, nil
    function fields.value(key)
        if key == fields.focus then return draft end
        if key == "seed" then return menu.info().seed end
        return values[key]
    end
    function fields.cancel()
        if fields.focus then window.text_input = false end
        draft, fields.focus, fields.warning, fields.selected = nil, nil, nil, false
    end
    function fields.commit()
        local key = fields.focus
        if not key then return true end
        if fields.warning then fields.selected = true; return false end
        if key == "seed" then
            if not pcall(menu.seed,draft) then fields.warning = "Use an unsigned 64-bit seed" end
        elseif key == "port" then
            local port = tonumber(draft)
            if not port or port < 1 or port > 65535 then fields.warning = "Port must be 1 to 65535" end
        elseif not ipv4(draft) then fields.warning = "Enter an IPv4 address" end
        if fields.warning then fields.selected = true; return false end
        if key ~= "seed" then values[key] = draft end
        fields.cancel()
        return true
    end
    function fields.edit(key)
        assert(limits[key], "unknown menu field")
        if fields.focus ~= key then
            if not fields.commit() then return end
            draft = fields.value(key)
            window.text_input = true
        end
        fields.focus, fields.selected = key, true
    end
    function fields.connect(join)
        if not fields.commit() then return false end
        local port = tonumber(values.port)
        if join then menu.join(values.address,port) else menu.host(port) end
        return true
    end
    -- Capture the endpoint the player saw, even if another beacon arrives
    -- between drawing the button and handling its click.
    local current = 1
    function fields.lan(servers, x, y, w, add, joined)
        if #servers == 0 then return false end
        if current > #servers then current = 1 end
        local server = servers[current]
        if #servers > 1 then
            w = w-76
            add(x+w+4,y,72,22,current.."/"..#servers.." >",function()
                current = current % #servers + 1
            end)
        end
        local endpoint = server.address..":"..server.port
        local room = w-8*(#endpoint+12)
        if room < 64 then
            endpoint = ":"..server.port
            room = w-8*(#endpoint+12)
        end
        local label = "Join LAN "..fit(server.name,room).."  "..endpoint
        add(x,y,w,22,label,function()
            fields.cancel()
            menu.join(server.address,server.port)
            joined()
        end)
        return true
    end
    function fields.reroll()
        fields.cancel()
        menu.seed()
    end
    local function insert(text)
        if fields.warning and not fields.selected then return end
        local key = fields.focus
        local value = (fields.selected and "" or draft)..text
        if #value > limits[key] then
            fields.warning = "Maximum "..limits[key].." characters"
            return
        elseif value:find(key == "address" and "[^%d.]" or "%D") then
            fields.warning = key == "address" and "Enter an IPv4 address" or "Use decimal digits only"
            return
        end
        draft, fields.selected, fields.warning = value, false, nil
    end
    function fields.event(e)
        local key = fields.focus
        if e.kind == "text" and key then
            insert(e.text)
        elseif e.kind ~= "key_down" then return false
        elseif e.key == "Tab" and not e.repeated then
            local info = menu.info()
            local order = {}
            if info.host and showSeed ~= false then order[1] = "seed" end
            if info.link == "offline" and info.coop then
                order[#order+1] = "address"
                order[#order+1] = "port"
            end
            if #order == 0 then return false end
            local i = e.shift and 1 or 0
            for j, name in ipairs(order) do if name == key then i = j end end
            fields.edit(order[(i + (e.shift and -2 or 0)) % #order + 1])
        elseif not key then return false
        elseif e.key == "Backspace" or e.key == "Delete" then
            draft = fields.selected and "" or draft:sub(1,-2)
            fields.selected, fields.warning = false, nil
        elseif not e.repeated then
            if e.key == "Escape" then fields.cancel()
            elseif e.key == "Return" then fields.commit()
            elseif e.ctrl and e.key == "A" then fields.selected = true
            elseif e.ctrl and e.key == "C" then
                pcall(function() window.clipboard = draft end)
            elseif e.ctrl and e.key == "V" then
                local ok, value = pcall(function() return window.clipboard end)
                if ok and value and value ~= "" then insert(value:match("^%s*(%S*)%s*$") or value) end
            end
        end
        return true
    end
    return fields
end

function menu.default(config)
    local c = config or {}
    local modes = c.modes or {"default"}
    local labels = c.labels or {}
    local min_width = 94
    for _, mode in ipairs(modes) do
        assert(type(mode) == "string" and not mode:find(","), "expected a mode identifier")
        min_width = math.max(min_width, #(labels[mode] or mode)*8+16)
    end
    menu.modes(table.concat(modes,","))
    local s, index, choice = menu.info(), 1, 1
    for i, mode in ipairs(modes) do if c.mode == mode then index = i end end
    if c.option then
        assert(#c.option.values > 0, "expected at least one launch option")
        for i, value in ipairs(c.option.values) do if c.option.value == value then choice = i end end
    end
    local accent = c.accent or mint
    local buttons, target = button_group()
    local fields, blocked = menu.fields(c.seed)
    local function status(info)
        if type(c.hint) == "function" then return c.hint(modes[index],info) end
        return c.hint
    end
    local function launch()
        if not menu.info().host or not fields.commit() then return end
        local _, allowed = status(menu.info())
        if allowed == false then return end
        if c.start then c.start(modes[index], c.option and c.option.values[choice])
        else menu.start(modes[index]) end
        blocked = menu.info().playing
    end
    if s.headless then
        if s.host then launch() end
        return
    end
    function window.on_event(e)
        if blocked or fields.event(e) then return end
        if e.kind == "button_down" then
            if s.link ~= menu.info().link then return end
            if not buttons.click(e) then fields.commit() end
        elseif e.kind == "key_down" and not e.repeated then
            if e.key == "Escape" then return true
            elseif e.key == "Return" then launch()
            elseif menu.info().host then
                if e.key == "Right" then index = index % #modes + 1
                elseif e.key == "Left" then index = (index-2) % #modes + 1
                elseif e.key == "R" and c.seed ~= false then fields.reroll() end
            end
        end
    end
    local title
    local links = {offline="Offline", host="Hosting", client="Connected", connecting="Connecting"}
    function window.on_draw(f, ui)
        s, blocked = menu.info(), false
        buttons.begin(f,ui)
        local w = math.min(470,f.width-28)
        local settings = (c.seed == false and 33 or 59) + (#modes > 1 and s.host and 26 or 0)
        local online = s.link ~= "offline"
        local content = settings + (online and 134 or s.coop and 70 or 0)
        local desired = content + (s.host and c.option and 58 or 46)
        local h = math.min(f.height-10,desired)
        local x, y = math.floor((f.width-w)/2), math.floor((f.height-h)/2)
        ui.rect(0,0,f.width,f.height,ink)
        ui.grid(0,0,f.width,f.height,12,0x2b3d51)
        if c.background then c.background(f,ui,s) end
        ui.rect(x-9,y-5,w+18,h+10,0x090f1d)
        ui.rect(x-7,y-3,w+14,h+6,0x111c2c)
        ui.rect(x-7,y-3,w+14,2,accent)
        title = title or text.layout(s.name,20)
        ui.push_clip(x,y,w-110,32)
        ui.label(x+4,y+3,title,paper)
        ui.pop_clip()
        local status_x = x+w-8*#links[s.link]-4
        ui.rect(status_x-12,y+13,6,6,online and accent or muted)
        ui.text(status_x,y+12,links[s.link],online and accent or muted)
        local function field(key,left,top,width)
            local active = fields.focus == key
            local value = fields.value(key)
            local over = target(left,top,width,22,function() fields.edit(key) end,"text")
            local border = active and (fields.warning and 0xff958a or accent) or over and muted or 0x30425b
            ui.rect(left,top,width,22,border)
            ui.rect(left+1,top+1,width-2,20,0x0a1320)
            if active and fields.selected then ui.rect(left+4,top+4,#value*8+4,14,0x30425b) end
            ui.text(left+6,top+7,value,active and accent or paper)
            if active and not fields.selected then ui.rect(left+6+#value*8,top+5,1,12,accent) end
        end
        if c.seed ~= false then
            ui.text(x+4,y+40,"Seed",muted)
            if s.host then
                field("seed",x+54,y+33,w-140)
                buttons.add(x+w-82,y+33,82,22,"Reroll",fields.reroll)
            else ui.text(x+54,y+40,s.link == "connecting" and "..." or s.seed,paper) end
        end
        local row = y + (c.seed == false and 33 or 59)
        if #modes > 1 and s.host then
            local step = math.floor((w+4)/#modes)
            if step < min_width then
                local mode = modes[index]
                buttons.add(x,row,w,22,(labels[mode] or mode).."  >",
                    function() index = index % #modes + 1 end,accent)
            else
                for i, mode in ipairs(modes) do
                    local width = i == #modes and w-(i-1)*step or step-4
                    buttons.add(x+(i-1)*step,row,width,22,labels[mode] or mode,
                        function() index = i end,i==index and accent or nil)
                end
            end
            row = row+26
        end
        if s.coop then
            local function toggle() menu.advertise(not s.advertise) end
            if s.link == "offline" then
                buttons.add(x+w-152,row,152,17,s.advertise and "List host: On" or "List host: Off",toggle)
                ui.text(x+4,row+7,"Join address",muted)
                ui.text(x+w-210,row+7,"Port",muted)
                row = row+20
                field("address",x,row,w-218)
                field("port",x+w-214,row,58)
                buttons.add(x+w-152,row,74,22,"Host",function() blocked = fields.connect(false) end)
                buttons.add(x+w-74,row,74,22,"Join",function() blocked = fields.connect(true) end)
                if not fields.lan(s.servers,x,row+28,w,buttons.add,function() blocked = true end) then
                    ui.text(x+4,row+35,"Searching for LAN games...",muted)
                end
            else
                local room = "UDP "..s.port..(s.playing and "  /  "..s.mode or "")
                if s.host then
                    room = room.."  "..s.lobby_name
                    buttons.add(x+w-178,row,88,22,s.advertise and "LAN on" or "LAN off",toggle)
                end
                ui.text(x+4,row+7,fit(room,w-(s.host and 184 or 96)),muted)
                buttons.add(x+w-86,row,86,22,s.host and "Stop host" or "Leave",function()
                    fields.cancel()
                    blocked = true
                    menu.leave()
                end)
                roster(ui,buttons,s,x,row+26,w,accent,false,modes[index],h < desired)
            end
        end
        local hint, allowed
        if s.host then hint, allowed = status(s) end
        local warning = fields.warning or (not fields.focus and s.notice)
        local note = warning or fields.focus and "Enter apply   Esc cancel" or hint
        if not s.host then
            note = s.link == "connecting" and "Connecting to "..s.address or
                   s.playing and "Waiting for admission" or "Waiting for host"
        end
        local footer = y+h-30
        if c.option and s.host then
            if note then ui.text(x+4,footer-13,fit(note,w-8),warning and 0xff958a or muted) end
            local label = c.option.label.."   "..tostring(c.option.values[choice]).."  >"
            buttons.add(x,footer,math.min(w-112,232),26,label,function()
                choice = choice % #c.option.values + 1
            end)
        else
            local width = s.host and w-116 or w-8
            ui.text(x+4,footer+9,fit(note or "Enter to start    Esc to exit",width),
                    warning and 0xff958a or muted)
        end
        if s.host then
            if allowed == false then
                ui.rect(x+w-104,footer,104,26,0x192638)
                ui.text(x+w-72,footer+9,"Start",muted)
            else
                buttons.add(x+w-104,footer,104,26,"Start",launch,accent)
            end
        end
        window.cursor = buttons.cursor
    end
end

-- Wrap existing handlers so the host can manage late arrivals during a game.
function menu.controls(allowAdmission)
    local event, draw = window.on_event, window.on_draw
    local buttons, cursor
    local waiting = 0
    if allowAdmission ~= false and menu.info().host then
        local change = menu.on_change
        function menu.on_change(s)
            if change then change(s) end
            waiting = 0
            for i=1,menu.capacity-1 do
                if s.roles[i] == "waiting" then waiting = waiting+1 end
            end
        end
    end
    local function toggle()
        if buttons then
            buttons = nil
            if cursor then window.cursor, cursor = cursor, nil end
        else
            buttons = menu.buttons()
        end
    end
    function window.on_event(e)
        if e.kind == "key_down" and not e.repeated then
            if e.key == "F2" then toggle(); return end
            if e.key == "Escape" then
                if buttons then toggle() else menu.finish() end
                return
            end
        end
        if buttons and (buttons.click(e) or e.kind == "button_down" or e.kind == "key_down") then return end
        if event then return event(e) end
    end
    function window.on_draw(f,ui)
        if draw then draw(f,ui) end
        if not buttons then
            local hint = waiting > 0 and "F2 "..waiting.." waiting   Esc Menu" or "F2 Roster   Esc Menu"
            ui.rect(6,6,12+#hint*8,18,ink)
            ui.text(12,11,hint,waiting > 0 and 0xffc662 or mint)
            return
        end
        buttons.begin(f,ui)
        local w = math.min(456,f.width-12)
        local x,y = math.floor((f.width-w)/2),math.floor(f.height/2)-71
        local s = menu.info()
        ui.rect(x-4,y-4,w+8,146,ink)
        ui.rect(x-4,y-4,w+8,2,mint)
        ui.text(x+4,y+7,"Roster",mint)
        buttons.add(x+w-94,y,94,20,"F2 Close",toggle)
        roster(ui,buttons,s,x,y+24,w,mint,allowAdmission ~= false)
        cursor = cursor or window.cursor
        window.cursor = buttons.cursor
    end
end

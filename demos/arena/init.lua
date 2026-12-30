game.name = "Solar Relay"
window.render_world = false

local sky = require("sky")
local keys = {"Left","Up","Down","Right"}
local arrows = {Left={-1,0}, Up={0,-1}, Down={0,1}, Right={1,0}}
local colors = {0x6de5ea,0xffad61}
local teams = {"Tide","Flare"}
local state = menu.info()
local mode, slot = state.mode, state.slot
local board = state.shared or {pilots={}, round=1, turn=0, winner=0}
local pilots = board.pilots
local function id(i) return "p"..i end
local function name(i) return i == 0 and "Host" or "Peer "..i end
local function signal()
    return keys[1+rng.random_int(state.seed,board.turn,4)]
end

-- Ties go to Tide. Slot order also decides who takes a vacant duel seat.
local function smaller()
    local balance = 0
    for _,p in pairs(pilots) do balance = balance + (p.team==1 and 1 or -1) end
    return balance <= 0 and 1 or 2
end

local function end_round()
    if mode == "story" or board.winner ~= 0 then return end
    local live = {}
    for _,p in pairs(pilots) do
        if p.alive then live[p.team] = true end
    end
    if live[1] and live[2] then
        board.contested = true
    elseif board.contested then
        board.winner = live[1] and 1 or 2
    end
end

function menu.on_change(s)
    state = s
    if not s.host then
        if s.shared then board, pilots = s.shared, s.shared.pilots end
        return
    end
    for i=1,menu.capacity-1 do
        if not s.roles[i] then pilots[id(i)] = nil end
    end
    local rival
    if mode == "duel" then
        for i=1,menu.capacity-1 do
            if s.roles[i] == "player" then rival = i end
        end
    end
    for i=0,menu.capacity-1 do
        if menu.supports(i,mode) and (mode ~= "story" or i == 0) then
            local key = id(i)
            if not pilots[key] then
                pilots[key] = {team=smaller(), charge=0, alive=s.roles[i]=="player"}
            end
            local p = pilots[key]
            if mode == "duel" and i > 0 then
                rival = rival or i
                p.team = 2
                if s.roles[i] ~= "player" then
                    p.alive = rival == i
                    menu.assign(i,p.alive and "player" or "spectator")
                end
            elseif mode == "teams" and s.roles[i] == "waiting" then
                menu.assign(i,"spectator")
            end
        end
    end
    end_round()
    menu.publish(board)
end

local function finish_story(result)
    menu.finish({mode=mode, charge=state.options.charge, result=result})
end

local function eliminate(i)
    pilots[id(i)].alive = false
    if mode == "teams" then menu.assign(i,"spectator") end
    end_round()
end

-- Two pilots can answer the same signal. The first answer advances the
-- relay. Never judge a late answer against a signal the pilot hasn't seen.
function menu.on_request(i, input)
    if type(input) ~= "table" or input.turn ~= board.turn or input.round ~= board.round then return end
    local key = input.key
    local p = pilots[id(i)]
    if not p then return end
    if board.winner ~= 0 or (mode == "teams" and not board.contested) then
        if key == "T" and mode == "teams" then
            p.team = 3-p.team
        elseif key == "Return" and i == 0 then
            board.round, board.winner, board.contested = board.round+1, 0, false
            local roles = menu.info().roles
            for j=0,menu.capacity-1 do
                local nextPilot = pilots[id(j)]
                if nextPilot then
                    nextPilot.charge = 0
                    nextPilot.alive = mode == "teams" or roles[j] == "player"
                    if nextPilot.alive then menu.assign(j,"player") end
                end
            end
            end_round()
        end
    elseif p.alive and (mode == "story" or board.contested) then
        if not arrows[key] then return end
        local hit = key == signal()
        board.turn = board.turn+1
        if not hit then
            if mode == "story" then finish_story("Signal lost. Try again."); return end
            eliminate(i)
        else
            p.charge = p.charge+1
            if mode == "story" then
                if p.charge == 3*state.options.charge then finish_story("Relay restored!"); return end
            elseif p.charge == state.options.charge then
                p.charge = 0
                for j=0,menu.capacity-1 do
                    local target = pilots[id(j)]
                    if target and target.alive and target.team ~= p.team then
                        eliminate(j)
                        break
                    end
                end
            end
        end
    end
    menu.publish(board)
end

local shownTurn, shownRound
function window.on_event(e)
    if e.kind ~= "key_down" or e.repeated then return end
    if state.host and e.key == "Return" then
        menu.on_request(0,{key=e.key, round=board.round, turn=board.turn})
        return
    end
    if shownTurn ~= board.turn or shownRound ~= board.round then return end
    local me = pilots[id(slot)]
    if not me then return end
    local switching = mode == "teams" and (board.winner ~= 0 or not board.contested)
    if switching then
        if e.key ~= "T" then return end
    elseif not me.alive or board.winner ~= 0 or not arrows[e.key] then
        return
    end
    local input = {key=e.key, round=shownRound, turn=shownTurn}
    if state.host then menu.on_request(0,input) else menu.request(input) end
end

local chapters = {"The last station falls silent.", "Realign the solar array.", "Bring the city back online."}
local white, gold, ink = 0xfff2d4, 0xffbb68, 0x15172d
local function center(ui,x,y,label,color)
    ui.text(x-#label*4,y,label,color)
end

local function keyboard(ui,x,y)
    local lit = signal()
    for i,key in ipairs(keys) do
        local cx = x + (i-2.5)*46
        local active = key == lit
        local color = active and ink or 0x928da9
        ui.rect(cx-20,y-16,40,36,active and 0xb95648 or 0x201d37)
        ui.rect(cx-20,y-16,40,32,active and gold or 0x34324e)
        ui.rect(cx-20,y-16,40,2,active and white or 0x494663)
        local dx,dy = unpack(arrows[key])
        for j=-2,2 do
            ui.line(cx-9*dx+j*dy,y-9*dy+j*dx,cx+3*dx+j*dy,y+3*dy+j*dx,color)
        end
        for j=0,8 do
            local a,b = cx+dx*(10-j),y+dy*(10-j)
            ui.line(a-j*dy,b-j*dx,a+j*dy,b+j*dx,color)
        end
    end
end

local function meter(ui,x,y,width,count,charge,color)
    local span = (width+3)/count
    for i=1,count do
        local left = math.floor((i-1)*span)
        local w = math.floor(i*span)-left-3
        ui.rect(x+left,y,w,9,i<=charge and color or 0x41425a)
    end
end

function window.on_draw(f,ui)
    shownTurn, shownRound = board.turn, board.round
    sky(f,ui)
    local me = pilots[id(slot)]
    if not me then return end
    local story, length = mode=="story", state.options.charge
    local height = 132
    for _ in pairs(pilots) do height = height+20 end
    if story then height = 174 end
    local x,y = math.floor(f.width/2),math.floor((f.height-height)/2)
    ui.rect(x-183,y-2,366,height+6,0x0d1023)
    ui.rect(x-181,y,362,height,ink)
    ui.rect(x-181,y,362,2,gold)
    local chapter = math.min(3, 1+math.floor(me.charge/length))
    local arena = mode == "duel" and "DUEL" or "TEAM ARENA"
    local title = story and chapters[chapter] or arena.."   /   Round "..board.round
    center(ui,x,y+15,title,gold)
    local won = board.winner ~= 0
    local ready = story or board.contested
    if ready and not won then
        keyboard(ui,x,y+50)
    else
        local prompt = won and teams[board.winner].." wins!" or
                       mode == "teams" and "Form two teams" or "Waiting for a rival"
        ui.rect(x-100,y+34,200,32,0x34324e)
        center(ui,x,y+46,prompt,won and colors[board.winner] or white)
    end
    if story then
        for i=1,3 do
            local cx = x+(i-2)*110
            local color = i<chapter and colors[1] or i==chapter and gold or 0x928da9
            center(ui,cx,y+87,"Circuit "..i,color)
            meter(ui,cx-46,y+102,92,length,me.charge-(i-1)*length,color)
        end
    else
        local row = y+80
        for i=0,menu.capacity-1 do
            local p = pilots[id(i)]
            if p then
                local color = colors[p.team]
                ui.rect(x-167,row,334,18,i==slot and 0x34324e or 0x22233e)
                ui.rect(x-167,row,3,18,color)
                ui.text(x-156,row+5,name(i)..(i==slot and " / You" or ""),white)
                ui.text(x-43,row+5,teams[p.team],color)
                if p.alive then
                    meter(ui,x+30,row+4,126,length,p.charge,color)
                else ui.text(x+30,row+5,"Spectator",0xb9abc7) end
                row = row+20
            end
        end
    end
    local hint = story and "Repair all three relay circuits."
        or "Match "..length.." signals to fire."
    local help = "Press the lit arrow key. A miss is fatal."
    if won or (mode == "teams" and not ready) then
        hint = mode == "teams" and "Press T to switch teams." or "Round over"
        help = state.host and "Press Enter to start the next round." or "Waiting for the host to start."
    elseif not me.alive then
        hint = "Spectating"
        help = mode == "teams" and "You play in the next round." or "You can take a vacant seat."
    elseif not ready then
        hint, help = "A second pilot is needed.", "Share the host address and port "..state.port.."."
    end
    center(ui,x,y+height-36,hint,white)
    center(ui,x,y+height-19,help,gold)
end
menu.controls(false)

local initial = menu.info()
if initial.headless then
  if initial.host then menu.start() end
  return
end

local lobby = require("lobby")
local backdrop = require("assets.backdrop")
local button, w = lobby.button, lobby.width
local ink, light, muted, mint, gold = 0x0e1425, 0xeaf1ff, 0x99abc9, 0x72ffdf, 0xffc662
local fields, busy = menu.fields()

local function launch()
  if not fields.commit() then return end
  busy = true
  menu.start()
end

local function leave()
  fields.cancel()
  busy = true
  menu.leave()
end

function window.on_event(e)
  if busy or fields.event(e) then return end
  if e.kind == "button_down" then
    if not lobby.click(e) then fields.commit() end
  elseif e.kind == "key_down" and not e.repeated then
    if e.key == "Escape" then return true
    elseif e.key == "Return" and lobby.info.host then launch()
    elseif e.key == "R" and lobby.info.host then fields.reroll() end
  end
end

local function field(ui, key, x, y, width)
  local active = fields.focus == key
  local over = lobby.target(x, y, width, 24, function() fields.edit(key) end)
  if over then lobby.cursor = "text" end
  local border = active and (fields.warning and 0xff8264 or mint) or over and muted or 0x324363
  ui.rect(x, y, width, 24, border)
  ui.rect(x+1, y+1, width-2, 22, ink)
  local value = fields.value(key)
  if active and fields.selected then ui.rect(x+4, y+5, #value*8+4, 14, 0x324363) end
  ui.text(x+6, y+8, value, active and mint or light)
  if active and not fields.selected then ui.rect(x+6+#value*8, y+6, 1, 12, mint) end
end

local function start(x, y, label)
  button(x, y, w, 26, label, launch, mint, true)
end

local links = {offline="OFFLINE", host="HOSTING", client="CONNECTED", connecting="CONNECTING"}
function window.on_draw(f, ui)
  local s = menu.info()
  busy = false
  local online = s.link ~= "offline"
  local compact = f.height < 310
  local h = online and (compact and 200 or 210) or s.coop and 180 or 78
  local y = math.min(math.floor((f.height-h+48)/2), f.height-h-40)
  backdrop(f, ui, s.seed, y-10)
  local x = lobby.panel(f, ui, y, h)
  ui.text(x, y+2, "WORLD SEED", gold)
  local status = links[s.link]
  local function toggle() menu.advertise(not s.advertise) end
  if s.link == "host" then status = "HOSTING  "..s.lobby_name:sub(1,18) end
  ui.text(x+w-#status*8, y+2, status, online and mint or muted)
  if s.host then
    field(ui, "seed", x, y+16, w-92)
    button(x+w-88, y+16, 88, 24, "REROLL", fields.reroll, gold)
  else
    ui.rect(x, y+16, w, 24, ink)
    ui.text(x+6, y+24, s.link == "connecting" and "..." or s.seed, light)
  end
  if online then
    local row = y + (compact and 70 or 74)
    ui.text(x+88, row-18, "UDP "..s.port, muted)
    if s.host then
      button(x+166, row-25, 72, 22, s.advertise and "LAN ON" or "LAN OFF", toggle, mint)
    end
    button(x+w-86, row-25, 86, 22, s.host and "STOP HOST" or "LEAVE", leave, 0xff8264)
    lobby.roster(x, row)
    if s.host then
      start(x, y+h-26, "START WORLD")
    else
      local hint = s.link == "connecting" and "CONNECTING TO "..s.address or
                   s.playing and "WAITING FOR ADMISSION" or "WAITING FOR HOST TO START"
      ui.text(x+math.floor(w/2)-4*#hint, y+h-17, hint, gold)
    end
  else
    start(x, y+50, "PLAY SOLO")
    if s.coop then
      ui.rect(x, y+92, w, 1, 0x324363)
      ui.text(x, y+105, "JOIN ADDRESS", muted)
      ui.text(x+144, y+105, "PORT", muted)
      button(x+206, y+101, 122, 18, s.advertise and "LIST HOST: ON" or "LIST HOST: OFF", toggle, mint)
      field(ui, "address", x, y+122, 138)
      field(ui, "port", x+144, y+122, 56)
      button(x+206, y+122, 59, 24, "HOST", function() busy = fields.connect(false) end, mint)
      button(x+269, y+122, 59, 24, "JOIN", function() busy = fields.connect(true) end, gold)
      local function lan_button(left, top, width, height, label, action)
        button(left, top, width, height, label, action, gold)
      end
      if not fields.lan(s.servers, x, y+152, w, lan_button, function() busy = true end) then
        ui.text(x, y+159, "SEARCHING FOR LAN GAMES...", muted)
      end
    end
  end
  local notice = fields.warning or (not fields.focus and s.notice)
  local hint = fields.focus and "ENTER APPLY    TAB NEXT    ESC CANCEL" or
               s.host and "R REROLL    ENTER PLAY    ESC QUIT" or "ESC QUIT"
  local text = notice and notice:upper() or hint
  ui.rect(0, f.height-20, f.width, 20, ink)
  ui.text(math.floor(f.width/2)-#text*4, f.height-14, text, notice and 0xff8264 or muted)
  window.cursor = lobby.cursor
end

-- Both the launch screen and the in-game roster use the HUD's pixel grid.
local floor = math.floor
local ink, panel, rim = 0x0e1425, 0x10162c, 0x324363
local light, muted, mint, gold = 0xeaf1ff, 0x99abc9, 0x72ffdf, 0xffc662
local colors = {mint, 0xff83c5, 0xffed71, 0xa7a3ff, 0xff995b}
local lobby = {width=328, info=menu.info()}
local targets, f, ui
local function contains(b, p)
  return p.x >= b.x and p.x < b.x+b.w and p.y >= b.y and p.y < b.y+b.h
end

function lobby.click(e)
  if not targets or e.kind ~= "button_down" or e.button ~= 1 then return end
  for _, b in ipairs(targets) do
    if contains(b, e) then b.action(); return true end
  end
end

function lobby.panel(frame, draw, y, h)
  f, ui, targets = frame, draw, {}
  lobby.cursor = "default"
  local w = lobby.width
  local x = floor((f.width - w) / 2)
  ui.rect(x-14, y-12, w+28, h+29, 0x090d20)
  ui.rect(x-12, y-10, w+24, h+20, panel)
  ui.rect(x-12, y-10, w+24, h+20, rim, true)
  for _, dx in ipairs({-1, 1}) do
    for _, dy in ipairs({-1, 1}) do
      local a, b = dx < 0 and x-12 or x+w+11, dy < 0 and y-10 or y+h+9
      ui.line(a, b, a-9*dx, b, gold)
      ui.line(a, b, a, b-7*dy, gold)
    end
  end
  return x
end

function lobby.target(x, y, w, h, action)
  local b = {x=x, y=y, w=w, h=h, action=action}
  targets[#targets+1] = b
  return contains(b, f)
end

function lobby.button(x, y, w, h, label, action, color, primary)
  local over = lobby.target(x, y, w, h, action)
  if over then lobby.cursor = "pointer" end
  local bg = primary and (over and light or color) or (over and rim or 0x1b253d)
  ui.rect(x, y, w, h, bg)
  ui.rect(x, y, w, 1, over and light or primary and 0xc2fff2 or rim)
  ui.rect(x, y+h-2, w, 2, primary and 0x329e94 or ink)
  ui.text(x+floor((w-8*#label)/2), y+floor((h-8)/2)-1, label, primary and ink or color or light)
end

-- Recolor the gameplay robe once for each occupied slot.
local robes = {}
function lobby.robe(i)
  if not robes[i] then
    local color = colors[i+1]
    local half = bit.band(bit.rshift(color, 1), 0x7f7f7f)
    local inks = {C=color, d=half+0x100d28, S=half+0x808080, ["#"]=ink}
    local image = canvas.load("assets/robe.png")
    local bytes, w = image:indexed()
    for j=1,#bytes do
      local replacement = inks[bytes:sub(j,j)]
      if replacement then image:point((j-1)%w, floor((j-1)/w), replacement) end
    end
    robes[i] = image
  end
  return robes[i]
end

function lobby.roster(x, y)
  local s, w = lobby.info, lobby.width
  local n = 0
  for i=0,menu.capacity-1 do
    local role, color = s.roles[i], colors[i+1]
    local top = y + 20*i
    ui.rect(x, top, w, 18, role and 0x1b253d or ink)
    ui.rect(x, top, 2, 18, role and color or 0x283450)
    ui.text(x+28, top+5, "P"..(i+1), role and color or 0x687897)
    if role then
      n = n + 1
      ui.image(x+8, top+3, lobby.robe(i))
      local who = i == 0 and "HOST" or "GUEST"
      ui.text(x+54, top+5, who..(i == s.slot and " / YOU" or ""), light)
      if s.host and role == "spectator" and i > 0 then
        lobby.button(x+105, top, 51, 18, "PLAY", function() menu.assign(i, "player") end, mint)
      end
      ui.text(x+166, top+5, s.playing and role:upper() or "READY", muted)
      if s.host and i > 0 then
        lobby.button(x+w-52, top, 52, 18, "KICK", function() menu.kick(i) end, 0xff8264)
      end
    else
      ui.text(x+54, top+5, "OPEN", 0x687897)
    end
  end
  ui.text(x, y-18, "LOBBY  "..n.."/"..menu.capacity, mint)
end

function lobby.toggle()
  lobby.open = not lobby.open
  targets = nil
  window.cursor = "default"
end

function lobby.overlay(frame, draw)
  local y = frame.top + floor(frame.height/2) - 78
  local x = lobby.panel(frame, draw, y, 156)
  local s = lobby.info
  ui.text(x+132, y+6, "SEED "..s.seed, muted)
  lobby.roster(x, y+24)
  lobby.button(x, y+132, 159, 24, "F2   RESUME", lobby.toggle, mint, true)
  lobby.button(x+165, y+132, 163, 24, s.host and "END WORLD" or "LEAVE WORLD", menu.finish, gold)
  window.cursor = lobby.cursor
end

function menu.on_change(s)
  -- Invalidate host actions when changing roles. A seed edit can already
  -- have redrawn the form before the engine delivers its notification.
  if s.link ~= lobby.info.link or not s.in_menu then targets = nil end
  lobby.info = s
  if s.in_menu then return end
  local watching = s.roles[s.slot] == "spectator"
  if watching then window.camera.follow = 0
  elseif lobby.watching then window.camera.follow = nil end
  lobby.watching, lobby.waiting = watching, 0
  for i=1,menu.capacity-1 do
    if s.host and s.roles[i] == "waiting" then
      if s.playing and menu.assign(i, "player") then
        s.roles[i] = "player"
      else
        lobby.waiting = lobby.waiting + 1
      end
    end
  end
end

return lobby

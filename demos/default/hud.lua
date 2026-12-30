window.frame_details = true
local damage = require("damage")
local cut = require("cut")
local s = require("controls")
local lobby = s.lobby
local cursors = require("cursors")
local palette = require("palette")
local min, floor, format = math.min, math.floor, string.format
local light, muted, warning = 0xc2cae0, 0x99abc9, 0xffc662

local function positions(f, ui)
  local width, range = f.width, f.grid_width
  local center = floor((f.left + floor(width / 2)) / f.map_scale) * f.map_scale
  local function project(x) return floor((x - center + range / 2) * width / range) end
  ui.rect(0, f.top - 2, width, 2, 0x283450)
  local x = project(f.left)
  ui.rect(x, f.top - 2, project(f.left + width) - x, 2, 0x91a6bd)
  for _, p in ipairs(f.players) do
    if p.center_x then
      x = project(p.center_x)
      if x >= 0 and x < width then ui.rect(x-1, f.top-4, 3, 4, p.color) end
    end
  end
end

local function metrics_layout(f)
  local width = min(f.width, 640) - 8
  local columns = floor((width - 8) / 8)
  local lines = {}
  local function row(...)
    local line = ""
    for _, field in ipairs({...}) do
      if #line + 2 + #field > columns then
        lines[#lines + 1], line = line, ""
      end
      line = line == "" and field or line .. "  " .. field
    end
    lines[#lines + 1] = line
  end
  local traffic, rtt = f.bytes_sec .. " B/s", "RTT " .. f.rtt .. " ms"
  if f.live then
    row("STREAM TICK " .. f.tick, "LIVE " .. f.live, "CACHED " .. f.cached, rtt)
    row("RX " .. traffic, "UNCONFIRMED SAMPLES " .. f.unconfirmed)
  else
    row((f.digest and "VERIFIED " or "TICK ") .. f.verified, "VIEW " .. f.tick,
        f.digest and "HASH " .. f.digest)
    row("ACTIVE CELLS " .. f.active_cells, "STEP " .. f.step_us .. " us", rtt, "TX " .. traffic)
  end
  if not f.footprint then
    local fields = {"VIEW " .. f.width .. "x" .. f.height,
                    format("X %d..%d", f.left, f.left + f.width - 1),
                    format("Y %d..%d", f.world_top, f.world_top + f.height - 1)}
    if f.active then table.insert(fields, 1, "ACTIVE " .. f.active) end
    row(unpack(fields))
  end
  return {x=4, w=width, h=#lines * 13 + 3, lines=lines, width=f.width, time=f.time_ms}
end

local function metrics_panel(f)
  -- Sample diagnostics at 10 Hz. Keep hit tests and player avoidance at display rate.
  local panel = s.panel
  if not panel or panel.width ~= f.width or f.time_ms - panel.time >= 100 then
    panel = metrics_layout(f)
  end
  local height = panel.h
  local top = (s.map and s.show_map and s.map.y + s.map.h or f.debug_bottom or f.top) + 3
  for _, p in ipairs(f.players) do
    if p.x and p.input and (f.slot < 0 or p.slot == f.slot) and
       p.x > -6 and p.x < f.width and p.y < top + height + 9 then
      top = f.top + f.height - height - 3
    end
  end
  panel.y = top
  return panel
end

function window.on_preview(f, fx)
  f.respawn_seconds = damage.respawn_seconds(f.slot)
  if f.respawn_seconds then return end
  -- Use the same bounds for previews, drawing and the next poll's hit tests.
  if f.station or (f.waiting and f.verified == 0) then
    s.map = nil
  else
    s.map = s.map or {w=f.map_width, h=f.map_height}
    s.map.x, s.map.y = f.width-f.map_width-6, f.top+6
    if f.debug_right and s.map.x < f.debug_right + 3 then
      s.map.y = f.debug_bottom + 3
    end
  end
  s.panel = window.frame_metrics and metrics_panel(f)
  if not (lobby and lobby.open) then cursors.preview(f, fx) end
end

local function tool_label(f, ui, player)
  local t = s.current()
  if t.first then
    if f.blocked then return "BLOCKED", 0xff8264 end
    local w, h = ui.size(s.prop(t))
    if w then return format("%s %dx%d", t.name, w, h) end
    return t.name
  elseif t.cut then
    local r = cut.radius(s.radius)
    return t.name .. (s.shift and " SQ" .. (2*r+1) or " R" .. r)
  elseif t.screen_cut then
    return t.name
  elseif t.op == "spray" then
    return format("SPRAY %dx%d", f.spray_width, f.spray_height)
  elseif t.op == "grab" or t.op == "drag" then
    return player.grip_x and "HOLDING" or f.ready and "READY" or "GRAB",
           f.ready and player.color or light
  end
  return t.name .. " R" .. s.radius
end

local function header(f, ui, player)
  local compact = f.width < 640
  if not compact then ui.text(8, 6, game.name:upper(), 0x72ffdf) end
  local x = compact and min(248, f.width - 184) or 356
  local damage_x = x + 104
  local hints = f.width >= x + 284
  local label, ink
  if player then
    label, ink = tool_label(f, ui, player)
    -- Even without the radius, a material name can fill more than 12 columns.
    if compact and #label > 12 and not s.current().cut then label = s.current().name end
    if #label > 12 then x = x - (#label - 12)*8 end
  end
  local left = compact and 8 or 99
  local waiting = f.waiting and not hints
  local mode = (waiting and "WAITING..." or f.mode) .. (f.demo and " DEMO" or "")
  local title = mode .. "   TICK " .. f.tick
  ui.text(left, 6, left + 8 * #title > x - 80 and mode or title, waiting and warning or light)
  if player then
    local pose = player.flying and "FLY" or player.grounded and "LAND" or
                 player.swimming and "SWIM" or "AIR"
    ui.text(x - 72, 6, "P" .. (f.slot + 1) .. " " .. pose, player.color)
    ui.text(x, 6, label, ink or light)
    ui.text(damage_x, 6, "DMG " .. damage.shown(player.slot), player.burning and 0xff8264 or muted)
  end
  if lobby and lobby.info.link ~= "offline" then
    local pending = lobby.waiting > 0
    local hint = pending and "F2 "..lobby.waiting.." WAITING" or "F2 LOBBY"
    if hints then
      ui.text(f.width - 104, 6, hint, pending and warning or muted)
    elseif pending then
      ui.rect(4, f.top+4, 106, 16, 0x10162c)
      ui.text(9, f.top+8, hint, warning)
    end
  elseif hints then
    ui.text(f.width - 104, 6, f.waiting and "WAITING..." or
            f.station and "F3  METRICS" or "M MAP F3 HUD", f.waiting and warning or muted)
  end
end

local function death_screen(f, ui, seconds)
  local status = seconds > 0 and "RESPAWNING IN " .. seconds or "WAITING FOR CLEAR SPAWN"
  local bar = f.top + f.height
  ui.rect(0, 0, f.width, f.top, 0x201522)
  ui.rect(0, bar, f.width, f.bottom, 0x201522)
  ui.text(floor(f.width / 2) - 32, 6, "YOU DIED", 0xff8264)
  ui.text(floor(f.width / 2) - #status * 4, bar + 10, status, light)
  window.cursor_visible = true
end

function window.on_draw(f, ui)
  if f.connecting then
    local x, y = floor(f.width / 2), floor((f.top + f.height + f.bottom) / 2)
    ui.rect(0, 0, f.width, f.top + f.height + f.bottom, 0x10162c)
    ui.text(x - #game.name*4, y-19, game.name:upper(), 0x72ffdf)
    ui.text(x-84, y, "CONNECTING TO HOST...", light)
    ui.text(x-32, y+19, lobby and "ESC MENU" or "ESC EXIT", light)
    return
  end
  if f.respawn_seconds then
    death_screen(f, ui, f.respawn_seconds)
    if lobby and lobby.open then lobby.overlay(f, ui) end
    return
  end
  palette.layout(s, f)
  if not (lobby and lobby.open) then cursors.draw(f, ui) end
  local bar, player = f.top + f.height, f.players[f.slot + 1]
  if lobby and lobby.watching then player = nil end
  ui.rect(0, 0, f.width, f.top, 0x0e1425)
  ui.rect(0, bar, f.width, f.bottom, 0x0e1425)
  header(f, ui, player)
  if player then
    palette.draw(s, f, ui, player)
  elseif lobby and lobby.watching then
    ui.text(8, bar+10, "SPECTATOR   FOLLOWING HOST", light)
    ui.text(f.width-74, bar+10, "ESC MENU", muted)
  else
    local status = f.waiting and f.verified == 0 and "WAITING FOR PEER" or "READ ONLY"
    ui.text(8, bar + 10, status, 0xbccbe2)
    if f.footprint then
      ui.text(142, bar + 10, format("FOOTPRINT %d TILES   FROZEN %d PAGES",
                                    f.footprint, f.frozen), 0xbccbe2)
    end
    ui.text(f.width - 74, bar + 10, "ESC EXIT", 0xbccbe2)
  end
  if s.map then
    positions(f, ui)
    if s.show_map then ui.minimap(s.map.x, s.map.y) else ui.minimap() end
  end
  local panel = s.panel
  if panel then
    ui.rect(panel.x, panel.y, panel.w, panel.h, 0x10162c)
    for i, line in ipairs(panel.lines) do
      ui.text(panel.x + 4, panel.y + 4 + (i-1)*13, line, 0xeaf1ff)
    end
  end
  if lobby and lobby.open then
    window.cursor_visible = true
    lobby.overlay(f, ui)
  end
end

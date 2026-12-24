# Pixelfall Lua API

## Startup

Each process runs the game directory's `init.lua` once before starting a
session. See the [minimal game](demos/minimal/init.lua) and the
[runnable examples](README.md#demos). Startup runs on hosts, joining clients,
solo games, replays and headless runs. Joining clients read the game name and
their local window settings. Pixelfall keeps the LuaJIT state until the session
ends. Callbacks share globals, loaded modules and captured local variables with
the startup script.

Game authors manage CPU time, memory and network use. Size your workloads for
the machines running the game. A valid call can still run out of memory or take
longer than one tick.

Only run games you trust. Scripts have access to the LuaJIT standard libraries
and [bundled Lua libraries](#bundled-lua-libraries). In startup scripts and the
role, world and window callbacks, relative paths in `io.open` and `dofile` start
in the game directory. `require("settings")` looks for `settings.lua` and then
`settings/init.lua` there. Pixelfall sets `package.path` to
`./?.lua;./?/init.lua` and clears `package.cpath`. Paths passed to `--record`
and `--replay` use the launch directory.

**Replay requires exactly the same Lua code used to record the session.** This
includes startup scripts, callbacks, the map generator and their modules. Keep
those files in place throughout play, replay and checkpoint restore. Pixelfall
checks the declared rules and simulation results. Matching the Lua source is the
game author's responsibility.

## Namespaces

Pixelfall provides these global tables in `init.lua`, modules, callbacks and the
[Lua console](#lua-console). Use them directly without `require`.

| Namespace | Purpose                             | Example                  |
| --------- | ----------------------------------- | ------------------------ |
| [game]    | Settings, lifecycle, log and state  | `game.on_tick`           |
| [window]  | Local input, camera and drawing     | `window.on_draw`         |
| [world]   | Terrain, players, props and edits   | `world.cell(x, y)`       |
| [net]     | Lobby, messages and public topics   | `net.lobby.tick`         |
| [timer]   | Tick timers and scheduled work      | `timer.after(60, fn)`    |
| [asset]   | Images, props and presentation      | `asset.image_load(path)` |
| [texture] | Shared textures and indexed pixels  | `texture.get(name)`      |
| [canvas]  | Editable canvases                   | `canvas.new(32, 32)`     |
| [text]    | Fonts, layouts, UTF-8 and templates | `text.layout("Hello")`   |
| [data]    | JSON, binary data and byte arrays   | `data.json_encode(t)`    |
| [rng]     | Seeds, random draws and noise       | `rng.random(seed, 0)`    |
| [mathx]   | Clamp, interpolate and truncate     | `mathx.clamp(x, 0, 1)`   |

Assign settings and callbacks on the table that owns them. For example,
`world.layout` configures the starting area and `text.layout` creates a text
layout. Assigning an unknown field or overwriting an engine function raises a
Lua error.

Keep namespace names available to the engine and your scripts. For example,
`local text = "Hello"` hides the `text` namespace in that scope. Use
`local message = "Hello"` so you can call `text.layout(message)`. When Pixelfall
looks up callbacks during setup, it reports an error if the namespace was
replaced. Each table has a protected metatable. Calling `getmetatable(window)`
returns `"window"`.

## Settings

Assign settings directly as in the [demo](demos/default/init.lua).

```lua
game.name = "Pixelfall"
window.title = "Pixelfall demo"
game.seed = 57017
```

Pixelfall reads the final `game.name` and `game.seed` after `game.on_role`
returns. Assigning either field after startup raises a Lua error. Omit an
optional setting or assign `nil` to use its default.

Settings can also come from a module, as in
`game.seed = require("settings").seed`. A missing `init.lua`, an uncaught Lua
error, an invalid setting value or a non-`nil` return from `init.lua` stops
startup. Pixelfall logs the error.

### Game settings

- `game.name` identifies the game built on Pixelfall and is required. Supply a
  string of 1 to 255 bytes without a zero byte. The host disconnects joining
  clients whose game name differs. The comparison is case-sensitive.
- `game.seed` sets the default seed for a new world. Supply a nonnegative
  integer below 2^53 or a decimal string from `"0"` through
  `"18446744073709551615"` for the full unsigned 64-bit range. The `--seed`
  option takes precedence. If both are absent, Pixelfall picks a random seed.
  Joining clients use the host's world and replays use the recorded seed.
- `game.debug` is a read-only boolean. It is `true` when this process starts
  with `--debug` and `false` by default. Read it in `init.lua`, its modules and
  callbacks on hosts and clients. Assignments raise a Lua error. The flag is
  local to each process. If it affects simulation behavior, use the same flag
  setting to record and replay the session.

See [world setup](#world-setup) for `game.rules_version`, `world.layout` and
`asset.presentation`.

### Window settings

- `window.title` sets the local window title. Supply a nonempty string without a
  zero byte. Before the window opens, the last assignment sets its initial
  title. Once the window opens, each assignment updates it immediately.
  Assigning `nil` restores the game name and leaves `window.title` as `nil`.
  Invalid values and window update failures raise a Lua error at the assignment
  and leave the previous value intact. Headless processes store the setting
  without opening a window.
- `window.text_input` enables SDL text events in the local window. Supply a
  boolean or `nil` (default off). Set it during startup or in a
  [local window callback](#window-input) as focus changes. Headless sessions
  never deliver text events. Invalid assignments and runtime update failures
  raise errors and preserve the previous setting. Failure to enable text input
  when opening a window stops startup.
- `window.ime_ui` tells the input method editor (IME) which elements the game
  can display. Use `"native"` or `nil` for the default system UI,
  `"composition"` for inline preedit text with system candidates, or `"all"` for
  game-drawn composition and candidate lists. Platform support varies. Set this
  by the end of `game.on_world` on hosts or `game.on_role` on clients. Late
  assignments and invalid values raise errors.
- `window.debug_render` toggles the local
  [collision and chunk overlay](README.md#lua-console). Read or assign this
  boolean in startup scripts, callbacks or the Lua console on hosts and clients.
  It defaults to `false` independently of `game.debug`. Assigning `nil` resets
  it to `false`. Other types raise a Lua error and preserve the setting. While
  enabled, a host draws the latest verified frame to match the live Box2D shapes
  and contact normals. Joining clients show their movement prediction field.
  Changes made after the viewer selects a snapshot apply to the next frame.
  Headless games and windows with `window.render_world = false` skip the
  overlay.
- `window.frame_metrics` adds diagnostics to the local [displayed frame][frame]
  independently of `window.frame_details` and `window.debug_render`. It defaults
  to `false`. Hosts and clients can set it in startup scripts, callbacks or the
  console. Set it to `true` while displaying a metrics panel and `false` or
  `nil` to stop. Other values raise an error without changing it. Changes apply
  to newly created frames.

The following boolean settings control each local window. Set them by the end of
`game.on_world` on hosts or `game.on_role` on clients. Late assignments and
values other than booleans or `nil` raise errors.

- `window.render_world` defaults to true. Set it to false for an opaque
  interface such as [chat](demos/chat/init.lua). The renderer clears the canvas
  to black and skips world shading, `window.on_preview`, the world texture
  upload and avatars. Simulation, camera tracking, input, the minimap and
  `window.on_draw` remain available.
- `window.frame_details` defaults to false. Enable it to copy players, pending
  input and region information into the [displayed frame][frame].
- `window.refresh_on_draw` defaults to false. Enable it for controls that need a
  [refresh event][events] after each presentation, for example a brush held
  still while the camera moves.

See [geometry and events](#geometry-and-events) for `window.margin_top` and
`window.margin_bottom`.

## Callback execution

| Callback                                    | Runs on                        |
| ------------------------------------------- | ------------------------------ |
| [`game.on_role(role)`](#role-callback)      | Host and client, even headless |
| [`game.on_world(seed)`](#world-callback)    | Host, even headless            |
| [`window.on_open()`](#window-callback)      | Host and client with a window  |
| [`window.on_event(e)`][events]              | Each window                    |
| [`window.on_motion(x, y, dx, dy)`][events]  | Each window                    |
| [`window.on_sample(s)`][sample]             | Local player, even headless    |
| [`window.on_characters`](#camera)           | Each window with a world       |
| [`window.on_preview(f, fx)`][frame]         | Each rendered world            |
| [`window.on_draw(f, ui)`][frame]            | Each window                    |
| [`game.on_start()`](#gameplay-callbacks)    | Host and client at start       |
| `game.on_player_join(slot)`                 | Host and client                |
| `game.on_player_leave(slot)`                | Host and client                |
| [Map layer callbacks](#scripted-landmarks)  | Host when generating terrain   |
| [`net.on_message` handlers][net-events]     | Host or client on delivery     |
| [`net.on_client_message`][net-events]       | Host at the next tick          |
| [`net.on_host_message`][net-events]         | Client on confirmed views      |
| [`world.on_prop`](#gameplay-callbacks)      | Host after prop events         |
| [Damage handlers](#damage-events)           | Host during simulation         |
| [`game.on_tick(tick)`](#gameplay-callbacks) | Host before each tick          |
| [`game.on_view(tick)`](#gameplay-callbacks) | Client on confirmed views      |
| [`game.on_stop()`](#gameplay-callbacks)     | Host and client at shutdown    |

Startup runs role, world and window callbacks in that order when applicable.
Solo games and replays use the host role because they run the simulation
locally.

## Role callback

Assign a function to `game.on_role` to finish local setup once Pixelfall knows
whether this process hosts or joins. For example, each process can label its own
window.

```lua
game.name = "Pixelfall"
function game.on_role(role)
    window.title = game.name .. " (" .. role .. ")"
end
```

Pixelfall calls the function once after `init.lua` returns, before it reads the
final settings. The argument is `"client"` for a joining process and `"host"`
for a process in the host role. In automatic mode the process that binds the
local port hosts. A client receives its role before the host accepts the join.

The callback runs in the same Lua state and game directory as `init.lua`. It can
change any startup setting. Pixelfall ignores return values. Omit the callback
or assign `nil` to skip it. Assigning a non-function value other than `nil`
raises a Lua error. An uncaught callback error stops startup and logs the error.

## World callback

The host calls `game.on_world(seed)` once after resolving the world seed and
before opening a window or advancing the first tick. Use this callback for
seed-dependent textures. Joining clients fetch them from the host.

`seed` is the exact unsigned 64-bit world seed as a decimal string. It reflects
the command-line override, the configured default or the randomly chosen seed.
During replay it comes from the recording header. Pass it directly to the
[seed helpers](#random-draws-and-child-seeds). Converting it to a Lua number can
lose precision. The `game.seed` setting retains the script's default.

The callback runs in the game directory. Omit it or assign `nil` to skip it.
Assigning any other non-function value raises a Lua error. Pixelfall ignores
return values. An uncaught error stops startup and is logged.

## Window callback

Pixelfall calls the optional `window.on_open()` once after opening the local
window, before entering the main loop. Use it to configure that process's
window. A client can still be waiting for the host to accept the join.

For example, capture the role during startup and use it when the window opens.

```lua
game.name = "Pixelfall"
function game.on_role(role)
    function window.on_open()
        window.title = game.name .. " (" .. role .. ")"
    end
end
```

The callback takes no arguments. Pixelfall ignores return values. Omit it or
assign `nil` to skip it. Assigning a non-function value other than `nil` raises
a Lua error. An uncaught error in the callback is logged and stops the session.

## Local controls and drawing

Each process owns its interface. The same callbacks run on the host and on
joining clients so the player can interact while waiting for a network update.
The window starts with a world view and no bindings, including Escape. A game
can omit every callback below. Assign a function or `nil`, even after startup.
Other values raise a Lua error. Uncaught errors are logged and end the session.

These callbacks run in the launch directory. Load game modules during startup.
Keep UI state local. Use samples and [messages](#client-and-host-messages) to
carry decisions into recorded ticks. Reading local key state directly in
`game.on_tick` can break replay. Queries and world commands that require
gameplay callbacks are unavailable here.

For example, this entire game binds Escape and moves a yellow target with the
mouse. A click pours water once. The target is private to this window.

```lua
game.name = "Water"

function window.on_event(e)
    if e.kind == "key_down" and e.key == "Escape" then return true end
    if e.editable and e.in_view and e.kind == "button_down" and e.button == 1 then
        window.press {
            op="fill", material="water", hide_cursor=true,
            x=e.world_x, y=e.world_y,
        }
    end
end

function window.on_draw(f, ui)
    if f.in_view then
        ui.rect(math.floor(f.x)-2, math.floor(f.y)-2, 5, 5, 0xffdd33, true)
    end
end
```

### Geometry and events

Assign `window.margin_top` and `window.margin_bottom` by the end of
`game.on_world` on the host or `game.on_role` on a client. Each setting reserves
a nonnegative integer number of logical pixels outside the world. Both default
to 0, and assigning `nil` restores 0. The initial window height,
`2 * (window.margin_top + 384 + window.margin_bottom)`, must fit a signed 32-bit
integer. The window system may reject large windows. Late assignments and
invalid values raise errors and preserve the previous setting.

Events and draw frames use logical pixels from the upper left, with Y increasing
downwards. One world cell fills one logical pixel. `width` and `height` describe
the visible world. The whole canvas is `width` by `top + height + bottom`. The
pointer `x`, `y` can be fractional or outside this area. Leaving the window
resets it to (−1, −1). With a world present, `left` and `world_top` locate the
first visible cell. The current grid starts at signed world coordinates
`origin_x`, `origin_y` and spans `grid_width` by `grid_height`. During resize,
events use the displayed crop until the new view arrives.

Events and connected frames include the pointer's world cell. `world_x` is
`left + math.floor(x)` and `world_y` is `world_top + math.floor(y) - top`. These
coordinates are not clamped. The boolean `in_view` is true inside the world
viewport, excluding the margins. It does not account for overlays or edit
permissions. Check `e.editable` separately before sending input.

`window.on_event(e)` handles window events in order, even in replay. Return
`true` to request exit, or `false` or `nil` to keep playing. Any other result
raises an error. The engine still exits on a system shutdown request. Each event
carries the geometry above, modifier flags `shift`, `ctrl`, `alt`, `gui`,
`caps_lock`, `num_lock` and a string `kind`. Events and draw frames also supply
the local keyboard focus flag `focused` and `time_ms`, elapsed milliseconds
since SDL initialization. Use this clock for local effects such as caret
blinking. Read event-specific fields only for the kinds listed below. Other
kinds omit those fields, so reading them returns `nil`.

- `"refresh"` runs before the first poll and when the slot, edit permission,
  pending count or flight state changes between polls. With
  `window.refresh_on_draw = true` it also runs after each presentation.
- `"key_down"` and `"key_up"` supply the physical SDL scancode name `key` (such
  as `"A"` or `"Escape"`), numeric scancode `code`, layout-dependent key name
  `symbol` and boolean `repeated`.
- `"text"` supplies the committed UTF-8 string `text` when `window.text_input`
  is enabled. It can contain more than one character. Keep handling editing keys
  such as Backspace in `"key_down"`.
- `"text_editing"` supplies the current uncommitted UTF-8 string `text` and
  SDL's selection `start` and `length` within that string. These are zero-based
  character positions and counts, with −1 for unavailable values. Replace the
  previous composition on every update, including empty strings. Insert only
  committed `"text"` events into the field.
- `"text_candidates"` supplies the IME's `candidates` string array, `selected`
  (one-based index or 0 for none) and `horizontal` flag. An empty list clears
  the candidates. Both editing events require text input. See `window.ime_ui`
  under [settings](#settings).
- `"clipboard"` signals a system clipboard change. `"keymap"` signals a keyboard
  layout change.
- `"motion"` supplies relative motion `dx`, `dy`. `"button_down"` and
  `"button_up"` supply `button` (1 left, 2 middle, 3 right) and `clicks`.
  `"wheel"` supplies scroll deltas `dx`, `dy`, with positive Y for up.
- `"resize"`, `"enter"`, `"leave"`, `"focus"` and `"blur"` report window,
  pointer and keyboard focus changes. Clear held keys on blur.
- `"shutdown"` gives Lua a chance to finish a stroke before a window close or
  interrupt. On normal exit, including a `true` return from an event, the engine
  allows up to 2.5 seconds for the host to process queued presses and input
  messages. Another exit request skips the wait.

For pointer tracking or dragging, define `window.on_motion(x, y, dx, dy)` to
receive mouse motion directly in the local window. It receives the logical
position and relative motion as four numbers, in event order. While installed,
it handles all motion in place of `window.on_event`, skipping creation of the
event table. Return values are ignored. Assign `nil` to resume `"motion"`
events. Use `window.on_event` when you need modifiers, edit permission or camera
geometry.

### Window input

Pixelfall adds live input fields and functions to the existing `window` table
before calling `window.on_open`. Use them from that callback, `window.on_event`,
`window.on_motion`, windowed `window.on_sample` (`s.window` is true),
`window.on_preview`, `window.on_draw` and the [Lua console](#lua-console) on the
host or client. Before the window opens and in headless games, these live fields
read as `nil` and reject assignments. The [window settings](#settings) and
callbacks remain available. Window functions use dot syntax and return no values
unless specified. Invalid values, access to window properties or calls outside
these callbacks, and failed SDL operations raise Lua errors. For optional
integrations such as the clipboard, use `pcall(copy, text)` or
`local ok, text = pcall(paste)` with helpers like these.

```lua
local function copy(text)
    window.clipboard = text
end

local function paste()
    return window.clipboard
end
```

- Assign `window.text_input = true` when a field takes keyboard focus. Assign
  `false` when leaving text entry. The local window starts and stops text events
  immediately. Reassigning the current state preserves composition. Changing
  this setting can bring up the system keyboard.
- `window.text_area(x, y, width, height, cursor)` positions the input method
  near a field or the active line of a multiline editor. Supply logical
  coordinates and positive sizes as signed 32-bit integers. The horizontal caret
  offset in pixels ranges from 0 through `width`. Pixelfall converts to window
  coordinates and reapplies the area on resize. The converted area must also fit
  signed 32-bit integers. Call `window.text_area()` to clear it.
- `window.clear_composition()` asks SDL to cancel the current composition. Clear
  the field's temporary text when cancelling or changing focus.
- Read `window.clipboard` for the system clipboard text as a UTF-8 string, empty
  when no text is available. Assign a NUL-free UTF-8 string to replace it. The
  read-only boolean `window.has_clipboard_text` reports whether nonempty text is
  available. Read the clipboard in response to a paste action.
- Read `window.key_down[name]` and `window.mouse_down[button]` for the latest
  polled keyboard and mouse state. These read-only booleans are false without
  the corresponding window focus. Use an SDL scancode name such as
  `window.key_down.A` or `window.key_down["Left Shift"]` and integer buttons
  from 1 through 32. Unknown names and invalid buttons raise errors. Use
  individual events to preserve press order within a poll.
- Assign `window.capture_mouse = true` to request pointer capture or `false` to
  release it. Reading this boolean reports actual capture, including automatic
  capture during a drag. End any drag on blur.
- `window.cursor_visible` is a boolean. Assign `false` to hide the system cursor
  while drawing your own, or `true` to show it.
- `window.cursor` holds the selected system cursor name. Assign `"default"`,
  `"text"`, `"pointer"`, `"wait"`, `"crosshair"`, `"progress"`, `"move"`,
  `"not_allowed"` or a resize name. The resize names use a direction (`n`, `s`,
  `e`, `w`, `ne`, `nw`, `se`, `sw`, `ns`, `ew`, `nwse` or `nesw`) followed by
  `_resize`, for example `"ew_resize"`.

### Unicode text and fields

Use [text templates](#text-templates) to build labels and
[`utf8`](#utf-8-library) for Unicode operations independent of the display.
`text.valid_utf8(text)` returns true for a well-formed UTF-8 string without
embedded NUL, including the empty string. It raises an error for non-strings. It
works in the main Lua state, including on a headless host. Validate incoming
peer text before publishing it for display.

`text.layout(text [, size [, width [, font [, spans]]]])` returns an immutable
handle for measuring, editing and drawing a UTF-8 string. Create and use layouts
in the same local callbacks as [window input](#window-input). Font availability
and shaping depend on the local machine. Keep the handle while its contents and
style are current. Lua collects unused handles.

- Supply NUL-free UTF-8 text. Pass a nonempty installed font family name
  (default `"sans"`) or a [game font](#game-fonts) handle. Size defaults to 14
  logical pixels for scalable fonts and one cell height for pixel fonts.
- A width wraps at words or individual graphemes for long words. Omit it or pass
  `nil` to wrap only at explicit line breaks. Size and width are positive
  integers in logical pixels. Pango stores coordinates in signed 32-bit units of
  1/1024 pixel. Keep the resulting layout dimensions within 2,097,151 pixels per
  axis. Split larger documents into separate layouts.
- Omit `spans` or pass `nil` for plain text. To decorate ranges, pass an array
  of tables with consecutive indices starting at 1. Each table needs a `style`
  of `"bold"`, `"italic"`, `"underline"` or `"strike"`. Its optional `first` and
  `last` offsets default to 0 and `#text`. Include `first` and exclude `last`.
  Ranges must be nonempty and can overlap to combine styles. The layout applies
  styles before measuring and wrapping. Text is always literal. The
  [chat demo](demos/chat/format.lua) parses its own markers in Lua.
- Spans and layout methods take zero-based byte offsets from 0 to `#text`. Each
  must be at a UTF-8 code point boundary. The selected substring between two
  offsets is `text:sub(first + 1, last)`. Invalid inputs and calls outside the
  local callbacks raise Lua errors.

For example, make the entire label bold and underline just the player name.

```lua
local prefix = "Welcome, "
local label = text.layout(prefix .. "Zoë", 14, nil, nil, {
    {style = "bold"},
    {style = "underline", first = #prefix},
})
ui.label(16, 16, label, 0xffffff)
```

Use colon syntax on a layout. Geometry is in logical pixels relative to its
upper left.

- `layout:size()` returns width and height.
- `layout:caret(offset)` returns the strong caret's X, Y and height.
- `layout:hit(x, y)` returns the nearest insertion offset and a boolean
  indicating whether the point was inside the layout. Round pointer positions to
  integers between −2,097,152 and 2,097,151 before calling.
- `layout:move(offset, direction)` returns a new byte offset. Use `"previous"`
  and `"next"` for logical grapheme boundaries, `"left"` and `"right"` for
  visual movement, or `"word_start"` and `"word_end"` for the preceding word
  start and following word end. Movement stops at the text boundaries.
- `layout:selection(first, last)` returns an array of rectangles with `x`, `y`,
  `width` and `height` for the range ending just before `last`. Pass the smaller
  offset first. An empty selection returns an empty array. Wrapped or
  bidirectional text can have several rectangles. For drawing, use
  `ui.highlight` to reuse the geometry directly in C.
- Draw the layout with `ui.label(x, y, layout, color)` in `window.on_draw`.
  Label origins use the same coordinate range as `layout:hit`. The renderer
  rasterizes only the ink inside the window and the current clip. It reuses that
  texture across consecutive frames for the same layout and visible region, even
  when the color changes. Layout and shaping still process the full text. Load
  fonts once and rebuild layouts when the text, style or wrapping changes.

#### Game fonts

Load fonts once in `window.on_open` and reuse them in
[local window callbacks](#window-input) on the host or client. Both constructors
return a font handle for the fourth argument of `text.layout`. Paths are
NUL-free UTF-8, relative to the game directory. They must name regular files
without symlinks or `..` components. Ship the files with each copy of the game.
The network doesn't transfer fonts. Invalid arguments, unreadable or malformed
files and calls outside local window callbacks raise Lua errors. Lua collects
unused font handles. Existing layouts keep their resources alive.

`text.font(path [, ...])` loads TrueType or OpenType files into a private
family. Supply matching faces together so style spans can select the bold and
italic designs. Pango chooses the closest face and uses installed fonts for
missing characters. Leave font files in place while playing.

```lua
local title
function window.on_open()
    local face = text.font("fonts/Regular.ttf", "fonts/Bold.ttf")
    title = text.layout("Level 3", 24, nil, face, {{style = "bold", first = 6}})
end

function window.on_draw(f, ui)
    ui.label(16, 12, title, 0xffffff)
end
```

`text.pixel_font(path, glyphs, cell_width, cell_height)` reads a PNG grid of
fixed-size cells. Use positive integer dimensions in source pixels. The image
must contain whole cells with no gaps between them. Include any desired spacing
inside each cell.

- List distinct UTF-8 code points in `glyphs`, left to right, then top to
  bottom. Supply at least one character, omit controls and leave any unused
  cells at the end. A missing character uses the `?` cell if present or a blank
  cell. Unmapped whitespace stays blank. Line breaks start new rows.
- A transparent PNG uses alpha as the mask. A fully opaque PNG uses brightness
  (white ink on black). The color passed to `ui.label` tints the mask.
- Omit size or pass `nil` for native pixels. Use a positive integer multiple of
  the cell height for nearest-neighbor enlargement. For example, size 16 doubles
  a 6 × 8 cell to 12 × 16. Layouts support wrapping, hit testing, selection,
  underline and strike. Bold and italic do not redraw pixel glyphs. Use scalable
  fonts for scripts that need joining or combining marks.

The [chat header](demos/chat/init.lua) pairs a
[symbol font](demos/chat/symbols.ttf) with a
[10-column atlas](demos/chat/caps.png). Its title uses these cells.

```lua
local chars = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789?!.:"
local caps = text.pixel_font("caps.png", chars, 6, 8)
local heading = text.layout("ROOM CHAT", 16, nil, caps)
```

#### Editing fields

The [chat field](demos/chat/field.lua) is a reusable single-line Lua editor.
Copy it into your game directory. This example lets each player edit a local
name. `Field.new` takes a byte limit and placeholder. Its optional third
argument is a function `shape(text, size)` returning a layout for the same text
with its original byte offsets. It also shapes the placeholder. For a custom
font, pass `function(s, size) return text.layout(s, size, nil, face) end`. Chat
uses it to preview formatting while editing. A click inside the bounds focuses
the field and a click outside releases it. `field:event(e)` returns `"submit"`
on Enter, `"truncated"` if some typed or pasted text exceeds the byte limit, and
`nil` otherwise. It inserts only whole graphemes that fit. If none fit, the
selection stays intact. The field keeps its own caret, selection, undo history
and scroll position.

```lua
game.name = "Name entry"
window.ime_ui = "composition"
local name = require("field").new(64, "Player name")
name:bounds(16, 16, 240, 32)

function window.on_open()
    name:focus(true)
end

function window.on_event(e)
    if name:event(e) == "submit" then
        window.title = name.text ~= "" and name.text or game.name
    end
end

function window.on_draw(f, ui)
    name:draw(f, ui, true)
end
```

### Sampling player controls

Event and sample tables include `slot` (zero-based local slot), `editable` (can
submit input), `pending` (number of unconfirmed presses at entry) and `flying`
(last confirmed flight state). Check `editable` before submitting. Window events
stay read-only until the first world frame appears. Sampling can start before
the first view. A read-only host can have slot −1 and a connecting client has
slot 0.

- `window.on_sample(s)` supplies held controls once per local input opportunity,
  including headless play. Return a
  [player sample](#lobby-characters-and-controls) without a tap. An empty table
  sends a neutral sample. Returning `nil` sends only queued presses. `s.step` is
  a positive local schedule index at `s.hz` (60 per second) and can skip on
  clients. `s.window` and `s.demo` indicate an open window and the `--demo`
  request. `s.left` is the world X of the player's reference 640-cell view, or
  zero before spawning. It stays tied to your character when the camera moves
  elsewhere. Replay and built-in benchmark scripts skip sampling. A client
  sample already assigned to `world.input[s.slot]` in a gameplay callback takes
  precedence for the next send.
- `window.press(sample)` queues one action in an editable event or sample
  callback. It defaults `tap` to true and returns nothing. The oldest press
  supplies the operation and target until acknowledged. A held sample supplies
  current movement during retries. Multiple presses keep their order. An invalid
  sample, a full queue (32 presses) or a call outside these callbacks raises an
  error.
- Call [`net.send_host(topic, value)`](#client-and-host-messages) in an editable
  `window.on_event`, `window.on_motion` or `window.on_sample` callback for a
  custom action. A client queues it for the next confirmed view. A host with a
  message handler queues it for the next tick.

### Camera

On either role, set the local view through `window.camera` at startup or in
callbacks. The camera keeps its target between updates. You can save
`local camera = window.camera` and read its fields to see the requested target,
even while waiting for a client view.

- Assign `camera.follow = slot` to track a character by integer slot (0 through
  4), including a player outside your view. While that slot is empty the default
  view applies. Tracking resumes when a character spawns in the same slot, even
  if a different player has joined. Reading `follow` gives the selected slot or
  `nil` when no slot was selected.
- Assign `camera.x, camera.y = x, y` to center the view at signed 32-bit integer
  world cell coordinates. Writing either field selects a fixed center and
  preserves the other coordinate, which starts at zero. Both fields read as
  `nil` outside fixed mode.
- Assign `camera.follow = nil` to clear either target and restore the initial
  behavior. The camera follows your character or uses the starting view before
  spawn. Observers follow an available character.

Each field is validated separately. An unknown field, invalid slot or invalid
coordinate raises a Lua error without applying that write. The camera is local
to the window and does not change who receives input. Headless sessions have no
display and scripted region stations keep their fixed crop. The center is
limited to available grids. Moving the camera does not activate simulation or
generate terrain. A joining client displays the confirmed crop until the new one
arrives.

The optional window callback `window.on_characters(slot, spawned)` runs on the
first available world view and when the viewer slot or set of spawned characters
changes. It skips fixed region stations. The viewer's `slot` is −1 for
observers. `spawned` contains five booleans indexed by slot + 1, including
distant characters. The callback can read `net.topic` to choose a target. Its
return values are ignored.

For example, press F to follow slot 2, use the arrow keys to pan, or press Home
to return to your character.

```lua
local camera = window.camera
function window.on_event(e)
  if e.kind ~= "key_down" then return end
  if e.key == "F" then camera.follow = 2 return end
  if e.key == "Home" then camera.follow = nil return end
  local x, y = camera.x or 320, camera.y or 500
  if e.key == "Left" then x = x - 8
  elseif e.key == "Right" then x = x + 8
  elseif e.key == "Up" then y = y - 8
  elseif e.key == "Down" then y = y + 8
  else return end
  camera.x, camera.y = x, y
end
```

### Displayed frame

`window.on_preview(f, fx)` runs over world pixels before texture upload.
`window.on_draw(f, ui)` runs after the world and players, before presentation.
Both receive the same copied table `f`. Use it to pass preview results to the
overlay. Each frame gets a fresh copy. The `fx` and `ui` function tables are
shared across frames, so keep your own state elsewhere. Return values are
ignored. Drawing can repeat or skip ticks and is independent of the client's
confirmed-view callback `game.on_view`.

While `f.connecting` is true, only `window.on_draw` runs. It has `width`,
`height`, `top`, `bottom`, pointer `x`, `y`, the session label `mode` and `slot`
(−1 for observers and connecting clients). Once connected, the frame also has
the camera and grid geometry above and the following fields.

- `map_width`, `map_height` include minimap padding. `map_scale` is cells per
  map pixel. `spray_width`, `spray_height` describe the stencil.
- `tick` and `verified` are numeric displayed and confirmed ticks. `waiting`,
  `demo` and `station` flag a waiting host, automatic controls and a fixed view.
- When the collision overlay is visible, `debug_right` and `debug_bottom` give
  the exclusive right and bottom edges of its readout in logical window
  coordinates. Use them to place other panels beside or below the readout.

With `window.frame_details = true`, connected frames also include these fields.

- `players` is an array of five records indexed by slot + 1. Each has `slot`,
  RGB `color`, `flying`, `grounded`, `swimming` and `burning`. A visible
  character has displayed top-left `x`, `y` and confirmed world cell `world_x`,
  `world_y`. Optional `center_x` is the world X for position indicators.
  Optional `grip_x`, `grip_y` locate a grip on screen.
- A player's optional `input` holds the displayed frame's confirmed sample.
  Visible targets use world coordinates. `pending` is an array of local
  prediction samples. Their targets keep their original world coordinates, even
  outside the current grid. The array is empty on the host.
- Region hosts supply `footprint` and `frozen`, the counts of region tiles and
  frozen pages, when a region footprint is present.

With `window.frame_metrics = true`, connected frames include these diagnostics.

- `rtt` is in milliseconds. `step_us` is the last host step's duration in
  microseconds, or zero on clients and when the step was unmeasured.
- `bytes_sec` is host transmission or client reception. The byte rate starts at
  zero until a full second has elapsed with metrics enabled. With hashing
  enabled, `digest` contains 16 hex digits.
- Hosts supply active tile and cell counts `active`, `active_cells`. Clients
  supply tile counts `live`, `cached` (extra prefetched tiles) and the count
  `unconfirmed` of samples awaiting confirmation.

Draw any cursors you want from the mouse, Lua state or player inputs.
[The cursor test](tests/ui/init.lua) uses keyboard and mouse modes and filters
players by team. Local filtering controls display only. To keep targets out of
shared views, set `hide_cursor = true`. A host can distribute positions to
selected players through [targeted messages](#client-and-host-messages).

### Drawing functions

Try the [sketchpad](demos/drawing/init.lua) for local shapes and clipping, the
[HUD](demos/hud/init.lua) for interactive controls, and the
[preview tools](demos/previews/init.lua) for effects on world pixels.

Call these functions with dot syntax during the corresponding callback. Unless
specified, coordinates and nonnegative sizes are signed 32-bit integers. Colors
range from 0 to `0xffffff` in RGB order. Functions return nothing unless
specified. Invalid arguments and calls outside the corresponding drawing phase
raise errors. A saved function cannot access an expired frame.

- `ui.rect(x, y, width, height, color [, outline])` fills a rectangle. Set
  `outline` to true for just its border.
- `ui.line(x1, y1, x2, y2, color)` and `ui.point(x, y, color)` draw a line or
  pixel. `ui.text(x, y, text, color)` uses SDL's 8 × 8 debug font. Text must be
  a string without embedded NUL. Use `ui.label(x, y, layout, color)` for
  [Unicode text](#unicode-text-and-fields). Both `ui.label` and `ui.highlight`
  use layout coordinates from −2,097,152 to 2,097,151.
- `ui.highlight(x, y, layout, first, last, color [, underline])` fills the
  selection behind a label. Call it before `ui.label` with the same origin and
  layout. For a one-pixel underline, pass `true` and call it after the label.
  The current clip applies. Use the same byte offsets as `layout:selection`. An
  empty range draws nothing. Reversed or invalid ranges raise an error. Each
  layout caches its latest fill and underline separately.
- `ui.ring(x, y, radius, color)` draws a one-pixel circular outline centered at
  `x, y` in native batches. The integer radius ranges from 0 (one point) through
  2,147,483,647. The current clip applies.
- `ui.grid(x, y, width, height, spacing, color)` draws a grid of single pixels
  in native batches. Dots start at `x, y` and repeat every `spacing` pixels to
  the right and down, excluding the right and bottom edges. Integer spacing
  ranges from 1 to 2,147,483,647. Clipping preserves the grid alignment.
- `ui.push_clip(x, y, width, height)` intersects the current clip with the
  rectangle for subsequent drawing. `ui.pop_clip()` restores the previous clip.
  Each frame starts unclipped. The stack grows as needed. Allocation failure or
  popping an empty stack raises an error.
- `ui.image(x, y, source [, w [, h [, opacity]]])` draws an
  [editable canvas](#editable-canvases), live image handle or resident texture
  name or ID in `window.on_draw`. It respects the current UI clip and blends
  alpha. Positive integer dimensions default to the source size and use
  nearest-neighbor scaling. Opacity ranges from 0 to 255 (default 255). Missing
  images and upload failures raise errors. Check `texture.info` before drawing a
  streaming asset. The renderer skips fully clipped and zero-opacity draws,
  reuses unchanged uploads across consecutive frames and drops them after a
  frame without visible draws.
- `ui.minimap(x, y)` updates the local chart and draws it at the given upper
  left. `ui.minimap()` updates exploration while hidden. Both require a world.
- `ui.size(id)` and `fx.size(id)` return placement width and height, or no
  values for an unbound ID. Use a [placement ID](#placement-and-projectiles) for
  every placement function. Pass a boolean `background` for the optional layer
  override. Setting it to true requires a binding with `allow_background`.
- `ui.outline(x, y, id, background, color, shadow)` draws the anchored
  silhouette or its bounding box while the mask loads.
- `fx.placement(x, y, id, background, color1, color2)` stripes obstructed cells
  and returns two booleans, blocked and mask pending. On a client, cells outside
  the live view and its two-tile margin count as blocked.
- `fx.paint(x, y [, radius])` previews surface paint in a disk of radius 1
  through 255. Omit the radius for the spray stencil.
- `fx.tint(x, y, radius, color, empty_only)` blends a disk of radius 0 through
  2,147,483,647 at half strength. Set `empty_only` to true to tint only air.
- `fx.pickable(x, y, slot, color)` highlights grabbable props and characters for
  slot 0 through 4 and returns whether the target can be grabbed.

### Building buttons in Lua

The [HUD demo](demos/hud/init.lua) builds its controls from input events and
drawing functions. Its [widgets module](demos/hud/widgets.lua) is ordinary Lua
in the game directory. For example, put this script beside a copy of
`widgets.lua` to make a button that counts clicks in the current window.

```lua
game.name = "Button"
local widgets = require("widgets")
local clicks = 0
local controls = {
    widgets.button(12, 12, 88, "Count", "Add one", function()
        clicks = clicks + 1
    end),
}

window.on_motion = widgets.motion

function window.on_event(e)
    widgets.event(controls, e)
end

function window.on_draw(f, ui)
    widgets.draw(controls, f, ui)
    ui.text(112, 18, tostring(clicks), 0xffffff)
end
```

Create the controls once. The module remembers which control received the press
and runs its callback only on release over that same control. A slider keeps
receiving drag motion beyond its bounds. Pass the same visible controls to both
functions so the drawn rectangles, hit tests and Tab order agree. The HUD also
checks for pointer capture before tinting the world.

## Lua console

**F8** is reserved in every window. The [console](README.md#lua-console) runs
Lua on the main thread in the same VM as `init.lua`. It shares globals, loaded
modules and the [API namespaces](#namespaces). Each submission is a separate Lua
chunk. Use a global for values you want to keep across submissions. Expressions
show all return values, including tables formatted as in [logging](#logging).
Syntax and runtime errors appear in the console. Changes made before a runtime
error remain in effect.

Type a namespace and a dot, such as `world.`, and press **Tab** to see its
fields. Completion includes optional callbacks and settings even when their
value is `nil`. It never runs a getter.

Commands run before the next host tick's gameplay callbacks or the next
confirmed client view's callbacks. They have that role's gameplay access,
including `game.state` on the host, and local window access. Normal restrictions
on frozen settings, editable input and drawing still apply. A client command
runs only on that client. While connecting or waiting for play, in scripted
region runs on the host, and in recordings or replays without a gameplay script,
commands run locally without a live gameplay context.

A long command blocks the game thread. Console code is not recorded. Changing
simulation state can cause replay verification to fail.

Opening the console delivers `"blur"` and closing it delivers `"focus"`. While
open, the console consumes input, suspends `window.on_sample` and replaces held
controls with neutral input. Window resize and shutdown still work. Draw
callbacks see an unfocused window with the pointer at (−1, −1). Polled keys and
buttons read false. Opening the console releases pointer capture. Capture
requests are ignored until it closes. F8 is always hidden from game input. The
console manages text entry independently and restores the game's current text
input setting and area when closed.

### Print

`print(...)` writes one entry to the local console, even while closed, starting
in `init.lua`. It calls `tostring` for each argument, separates values with tabs
and returns no values. Conversion errors propagate to the caller. A call with no
arguments writes a blank line. Headless games retain Lua's standard output. The
engine log level has no effect on `print`.

The first `print` or **F8** allocates console storage. Closing the console
releases its text layouts and textures. Already submitted commands still run.
The session keeps the latest 256 output entries and 64 commands. Each holds up
to 4,096 bytes. Invalid UTF-8 and zero bytes in output become replacement
characters. Long output ends in an ellipsis. Oversized edits and submissions
beyond the 16 pending commands leave the draft intact and display an error.

## Logging

`game.log(level, value, ...)`

Write one line to the local engine log. Pass a case-insensitive level (`debug`,
`info`, `warn` or `error`) and one or more Lua values. The engine applies the
same log threshold as for C messages. The function returns no values. An invalid
level or a missing value raises a Lua error.

For example, place this call in `init.lua`.

```lua
game.log("info", "Starting", { spawn = { x = 12, y = 30 }, ready = true })
```

The logger separates values with spaces, escapes control characters and quotes
strings inside tables. It prints each table entry as `[key] = value` in Lua's
iteration order and marks cycles with `<cycle>`. Functions, threads, userdata
and LuaJIT cdata appear as type names such as `<function>`. The logger formats
the whole line in memory before writing it. Repeated references expand each
time. Running out of Lua stack space or memory raises a Lua error.

## Bundled Lua libraries

Pixelfall loads these libraries before running game code on hosts and clients,
including headless games and replays. Each Lua state has its own module cache.
The bundled names take precedence over game files.

Use `utf8`, `lpeg`, `table.new` and `table.clear` directly or load them with
`require`. Use `local buffer = require("string.buffer")` for byte buffers. If
the LuaJIT build lacks a required table or buffer module, startup fails and the
log names the missing module.

### Patterns with LPeg

Use the global `lpeg` table to parse commands or map data. Build a pattern once
and reuse it. This example reads a lowercase material name and a decimal count
and rejects trailing text.

```lua
local name = lpeg.C(lpeg.R("az")^1)
local amount = lpeg.R("09")^1 / tonumber
local give = lpeg.P("/give ") * name * " " * amount * -lpeg.P(1)
local material, count = give:match("/give sand 12")
assert(material == "sand" and count == 12)
assert(give:match("/give sand 12x") == nil)
```

`lpeg.P` matches a literal string or a specified number of bytes, `lpeg.R`
matches a byte range and `lpeg.C` captures the matched string. The example uses
`*` for sequence, `^1` for one or more repetitions and `/ tonumber` to convert
the digits to a number. The final `-lpeg.P(1)` requires the end of the input.

`pattern:match(text [, start])` starts at a one-based byte position (default 1).
It returns the captures, the position after a match without captures, or `nil`
on failure. Invalid patterns and capture errors raise Lua errors. See the
[LPeg 1.1 manual](https://www.inf.puc-rio.br/~roberto/lpeg/lpeg.html) for
grammars, captures and other operators. Use explicit ranges for replayable rules
because `lpeg.locale()` depends on the process locale.

### Reusing tables and byte buffers

- `table.new(array, hash)` returns an empty table with space for the expected
  number of array elements and other keys. Pass nonnegative integer counts.
  `table.clear(t)` removes every entry in place, keeps the allocated space and
  returns nothing. The [flash generator](demos/default/assets/flash.lua) reuses
  a pixel table across frames. See
  [LuaJIT extensions](https://luajit.org/extensions.html).
- `buffer.new([size])` returns a growable byte buffer with an optional initial
  capacity in bytes. `buf:put(...)` appends strings or numbers. `buf:get([n])`
  removes and returns up to `n` bytes from the front, or all remaining bytes if
  omitted. `#buf` counts unread bytes. `buf:reset()` discards them and keeps the
  storage. Both `put` and `reset` return the buffer. The
  [castle generator](demos/default/map/castle.lua) uses one buffer for
  successive walls.

```lua
local buffer = require("string.buffer")
local rows = buffer.new(4)
rows:put("w\0", "gg")
local pixels = rows:get()
assert(pixels == "w\0gg" and #rows == 0)
assert(texture.crop(pixels, 2, 2, 0, 1, 2, 1) == "gg")
```

Wrong argument types and allocation failures raise Lua errors. See the
[LuaJIT buffer manual](https://luajit.org/ext_buffer.html) for additional
methods. Use [Pixelfall serialization](#data-serialization) for messages and
saved state that need stable key ordering.

### UTF-8 library

The global `utf8` table comes from
[luautf8 0.2.1](https://github.com/starwing/luautf8/blob/0.2.1/README.md#usage)
for LuaJIT. The linked manual describes optional arguments and error cases for
all functions.

Lua strings still contain bytes. `#s` counts bytes, `utf8.len(s)` counts code
points and `utf8.grapheme_indices(s)` groups code points into graphemes such as
a letter with combining marks or a joined emoji. Library indices are one-based
with inclusive ends. [Layout offsets](#unicode-text-and-fields) count bytes from
zero.

```lua
local s = "e" .. utf8.char(0x301) .. "猫"
assert(#s == 6 and utf8.len(s) == 3)
assert(utf8.normalize_nfc(s) == "é猫")
local clusters = {}
for first, last in utf8.grapheme_indices(s) do
    clusters[#clusters + 1] = s:sub(first, last)
    -- The equivalent layout selection is layout:selection(first - 1, last).
end
assert(#clusters == 2)
```

- `utf8.isvalid(s)` checks encoding and allows NUL. Use `text.valid_utf8(s)` for
  display text in the main state. `utf8.invalidoffset(s)` returns the first
  invalid byte position or `nil`. `utf8.clean(s [, replacement])` returns
  repaired text and a boolean indicating whether the original was valid.
  Validate untrusted strings first. Other operations can raise Lua errors on
  malformed text, invalid arguments or out-of-range positions.
- `utf8.sub(s, first [, last])`, `insert`, `remove` and `byte` use code point
  positions. Negative positions count from the end. `byte` returns numeric code
  points. `utf8.char(...)` builds a string from code points. `reverse` reverses
  text and `escape` expands Unicode escapes.
- `utf8.codes(s)` iterates byte positions and code points.
  `utf8.codepoint(s, i)` reads a code point at byte position `i`.
  `utf8.offset(s, n)` returns the byte positions of the nth code point or `nil`
  past the end. The position just after the final code point is `#s + 1`. See
  also `charpos` and `next`.
- `utf8.find`, `match`, `gmatch` and `gsub` work like Lua string patterns with
  Unicode character classes. For example, `utf8.match(s, "^%s*(.-)%s*$")` trims
  Unicode whitespace. `utf8.charpattern` is a byte pattern for one UTF-8
  sequence in valid text.
- `utf8.upper`, `lower`, `title` and `fold` map case. `ncasecmp(a, b)` compares
  ignoring case and returns −1, 0 or 1. `utf8.isnfc(s)` checks normalization.
  `utf8.normalize_nfc(s)` returns NFC text and whether it was already
  normalized.
- `utf8.width`, `widthindex` and `widthlimit` work in terminal columns. Use
  `text.layout` for pixel measurements. `utf8.version` gives the library
  version.

## Text templates

`text.template(text, values)` returns a string with each `{name}` replaced by
the matching field in the `values` table. It runs locally on hosts and clients,
including during startup and headless play.

```lua
local player = {name = "Zoë", score = 12}
local label = text.template("{name} scored {score} points", player)
assert(label == "Zoë scored 12 points")
assert(text.template("{{{name}}}", player) == "{Zoë}")
```

Names are case-sensitive. Start with an ASCII letter or underscore and continue
with letters, underscores or digits. Use `{{` and `}}` for literal braces. You
can repeat fields, as in the [chat toolbar hints](demos/chat/init.lua).

Field values can be strings, finite numbers or booleans. Numbers use Lua's usual
string conversion. Booleans produce `true` or `false`. The helper reads fields
directly, ignores metatables and never evaluates expressions. It copies string
values literally, including braces and zero bytes. Use
[`text.valid_utf8`](#unicode-text-and-fields) to check text for display.

Invalid arguments, malformed braces or names, missing fields and unsupported
field values raise Lua errors.

## Data serialization

These helpers run locally on the host and client, including during startup. Use
them for [private script state](#script-state).
[Peer messages](#client-and-host-messages) and [public topics](#public-state)
encode and decode Lua values automatically using the binary format below. Each
API applies its own byte limit.

- `data.json_encode(value)` returns compact JSON text. `data.json_decode(text)`
  reads one JSON value from a string. Strings and object keys must be valid
  UTF-8. Numbers decode to Lua doubles, so use decimal strings for large IDs and
  seeds that must stay exact.
- `data.binary_encode(value)` returns a string in Pixelfall's binary format.
  `data.binary_decode(bytes)` reads one such value. Strings and object keys can
  contain arbitrary bytes. Whole numbers from −2^32 through 2^32 − 1 use compact
  integers. All other numbers, including negative zero, use 64-bit floats. The
  decoder requires the shortest encoding of each number and length, with object
  keys in strictly increasing byte order. Use JSON for interchange with other
  applications.

Both formats accept booleans, finite numbers, strings, nulls and tables. Use
`data.null` to keep a null field or array element. Encoding `nil` also writes
null. Decoding null always returns `data.null`.

Plain tables with consecutive integer keys from 1 encode as arrays. Tables with
only string keys encode as objects, with keys sorted by byte value for replay.
An empty table `{}` encodes as an object. Use `data.array()` to create an empty
array. Arrays created this way or returned by a decoder keep their array shape
when you remove the last element. Adding string keys to these arrays makes
encoding fail. Decoders return plain Lua tables and copy repeated references
independently.

```lua
local round = {scores = {3, 0}, winner = data.null, events = data.array()}
local json = data.json_encode(round)
-- {"events":[],"scores":[3,0],"winner":null}
local bytes = data.binary_encode(round)
assert(data.binary_decode(bytes).scores[1] == 3)
assert(data.json_decode(json).winner == data.null)
```

The explicit helpers use Lua strings for encoded data. Size your inputs and
outputs to fit available memory. Repeated references to a table encode its
contents each time. Nested tables use Lua stack space for their entries and
iterators. Invalid arguments, unsupported values, cycles, custom metatables,
sparse or mixed tables and insufficient stack space or memory raise Lua errors.
Decoders reject malformed input, duplicate keys and trailing data.

## Math and image helpers

These functions run locally in scripts and callbacks. They have no shared state.
Pass seeds explicitly. Use [the world callback](#world-callback) when a draw
depends on the resolved seed.

Invalid argument types, nonfinite numbers and values outside the ranges below
raise Lua errors. Byte arrays are binary Lua strings, including any zero bytes.
Operations return new values and leave their inputs unchanged.

### Math

- `mathx.clamp(value, low, high)` returns the nearest number to `value` in the
  inclusive interval from `low` to `high`. The bounds must be in ascending order
  or equal.
- `mathx.lerp(a, b, t)` returns the linear interpolation between two numbers.
  The weight `t` ranges from 0 (return `a`) to 1 (return `b`).
- `mathx.trunc(value)` rounds toward zero. For example, `mathx.trunc(-2.7)`
  returns -2.

### Random draws and child seeds

The engine's SplitMix64 generator takes a seed and a zero-based draw index. Both
accept the same numbers and decimal strings as `game.seed`. Sampling the same
index always gives the same result, regardless of call order.

- `rng.seed_word(seed, index)` returns the full 64-bit draw as a decimal string.
  Pass it to another helper or assign it to `game.seed` without losing
  precision.
- `rng.seed_mod(seed, divisor [, shift])` returns the seed shifted right by
  `shift` bits (0–63, default zero) modulo the positive integer `divisor` below
  2^53. It preserves all seed bits before shifting.
- `rng.seed_xy(seed, x, y)` returns a decimal seed for two signed 32-bit integer
  coordinates. The draw index packs `y` in the high 32 bits and `x` in the low
  32 bits.
- `rng.random(seed, index)` returns a number in `[0, 1)` using the high 53 bits
  of the draw.
- `rng.random_int(seed, index, bound)` returns an integer from zero through
  `bound - 1` by taking the full draw modulo `bound`. The bound must be an
  integer from 1 through 2^53 − 1.
- `rng.random_bytes(seed, index, count)` returns a string of `count` bytes for
  an integer count from 0 through 2,147,483,647. Each byte is the high byte of
  one draw, starting at `index` and advancing by one modulo 2^64.
- `rng.random_grid(seed, x, y, width, height, choices [, bits [, step_x [, step_y]]])`
  returns a row-major byte string. For each pixel `(px, py)` starting at
  `(x, y)`, it uses the low `bits` of the `seed_xy` draw at
  `(floor(px / step_x), floor(py / step_y))`. The bit count is an integer from 1
  through 64 and defaults to 64. Each step is an integer from 1 through 2^53 − 1
  and defaults to 1. Larger steps repeat each draw over a block of pixels. Pass
  `nil` for `bits` to use all 64 bits with custom steps. Pass an integer
  `choices` from 1 through 256 to get the remainder modulo that number. Pass a
  nonempty string to use the remainder modulo its length as a zero-based offset
  into the string. For example, `"ggJ"` gives `g` twice the weight of `J`. All
  coordinates must fit signed 32-bit integers. The
  [byte grid dimensions](#byte-arrays-and-indexed-textures) apply. Adjacent
  rectangles sample the same field.

### Noise

- `rng.noise2d(seed, x, y)` returns smooth value noise in `[0, 1)`. Each
  coordinate can be fractional, from -2^31 through 2^31 - 1. At integer
  coordinates the value uses the high 53 bits of `rng.seed_xy`, scaled like
  `rng.random`. Between lattice points it interpolates along each axis with the
  cubic weight `t * t * (3 - 2 * t)`.
- `rng.noise_grid(seed, x, y, width, height, spacing)` returns a row-major byte
  string with the image dimensions described below. All pixel coordinates must
  fit signed 32-bit integers. Spacing is an integer from 1 through 2^53 − 1
  pixels per lattice step. For each pixel `(px, py)` starting at `(x, y)`, the
  byte is `floor(256 * rng.noise2d(seed, px / spacing, py / spacing))`. Use the
  same seed and spacing for neighboring patches.

### Byte arrays and indexed textures

The [Courier skyline](demos/courier/skyline.lua) maps noise to window colors,
packs the buildings into a byte string and scales it to a repeating sky tile.

- `data.bytes_count(data, byte)` returns the number of occurrences of an integer
  byte from 0 through 255 in a string.
- `data.bytes_map(data, lookup)` returns a string of the same length as `data`.
  Each byte `b` becomes `lookup:byte(b + 1)`. Supply exactly 256 lookup bytes.
  Both `bytes_count` and `bytes_map` accept empty data.
- `data.bytes_pack(values)` returns a byte string from an array of integer bytes
  from 0 through 255. Use consecutive indices starting at 1. An empty array
  returns an empty string.
- `texture.color(byte)` returns the engine's numeric `0xRRGGBB` color for an
  integer palette index from 0 through 255, or 0 for an unknown or zero index.
- `texture.is_paint(byte)` returns true for an integer index from 0 through 255
  that can be used as ordinary paint. Zero, reserved effects and unknown indices
  return false. Zero is allowed in images to show the underlying material.

Byte grids and image transforms use one byte per pixel in row-major order. Use
positive integer dimensions with a product that fits a signed 32-bit index. The
resulting string must fit in Lua. The input string must contain exactly
`width * height` bytes. Both transforms preserve arbitrary byte values, so they
also work on masks and noise. They return pixel strings only.
[Image handles](#managing-texture-lifetimes) store each dimension in 16 bits.
[Shared catalog entries](#texture-catalog) also store pixel offsets in 16 bits.

- `texture.resize(pixels, width, height, new_width, new_height)` returns an
  image of the new dimensions using the engine's nearest-neighbor sampling at
  destination pixel centers.
- `texture.crop(pixels, width, height, x, y, crop_width, crop_height)` returns
  the specified rectangle. Its top left corner uses zero-based integer
  coordinates and the entire rectangle must fit inside the input.
- `texture.rows(rows [, transparent])` returns `pixels, width, height` from an
  array of equal-length, nonempty byte strings, one per row. Pass a single-byte
  string such as `"."` to replace that byte with transparent zero. With the
  marker omitted, each row is copied as given. For example,
  `asset.image(texture.rows({"g.g", ".J."}, "."))` creates a 3 × 2 image.

For example, generate a patch of green and brown pixels and count the green ones
after scaling.

```lua
local seed = rng.seed_word(57017, 4)
local field = rng.noise_grid(seed, -16, 0, 32, 32, 8)
local lookup = string.rep("b", 128) .. string.rep("g", 128)
local pixels = data.bytes_map(field, lookup)
local scaled = texture.resize(pixels, 32, 32, 64, 64)
game.log("info", "Green pixels", data.bytes_count(scaled, string.byte("g")))
```

## Editable canvases

Use a canvas to draw a sprite, compose a HUD or generate prop art. Each canvas
owns mutable, straight-alpha RGBA pixels in the local Lua state. Edits stay
local. Export indexed bytes to make immutable world assets. See
[Afterglow](demos/afterglow/init.lua) for a layered landscape with a moving
reflection and [Magic Circles](demos/circles/seal.lua) for animated arcs with
separate glow layers.

Both roles can create and edit canvases, including at startup and headlessly.
Shaped text and `ui.image` require the local window as described below. Lua
releases canvases when unused. Allow four bytes per pixel, plus scratch space
for filters, flood fill and byte conversions. Invalid types, ranges, data or
allocation failures raise Lua errors. Edits return nothing. Methods use colon
syntax.

### Creating and exporting

Use integer dimensions from 1 to 65,535 with at most 16,777,216 pixels in total.
Byte strings are row-major, top row first, with no padding. Colors are integer
`0xRRGGBB` values. Alpha and opacity are integers from 0 (transparent) to 255
(opaque, the default for a supplied color).

- `canvas.new(w, h [, rgb [, alpha]])` returns a canvas filled with the given
  color or transparent black when omitted.
- `canvas.load(path)` returns a canvas decoded from a game-relative PNG,
  preserving color and alpha. Both roles can read their own files. The same path
  restrictions as `texture.read` apply.
- `canvas.rgba(bytes, w, h)` copies exactly four bytes per pixel, red, green,
  blue and alpha, into a new canvas. `c:rgba()` returns a snapshot as
  `bytes, w, h` in that order.
- `canvas.indexed(bytes, w, h)` copies one paint index per pixel into a new
  canvas. Zero gives transparent black. Try `canvas.indexed(image:pixels())` or,
  for a resident catalog entry, `canvas.indexed(texture.get(id))`.
- `c:indexed()` returns a snapshot as `bytes, w, h`. Alpha below 128 becomes
  zero. Other pixels map to the nearest paint as in `texture.index`. The host
  can call `asset.image(c:indexed())` or `texture.add("badge", c:indexed())`
  during the corresponding [asset](#managing-texture-lifetimes) or
  [catalog](#texture-catalog) phase.
- `c:size()` returns `w, h`. `c:get(x, y)` returns `rgb, alpha` at an in-bounds
  pixel. Prefer bulk methods for large regions.

### Drawing and text

Coordinates start at the upper left at (0, 0), increasing right and down. Use
integers from −16,777,215 to 16,777,215 unless specified. Drawing outside the
canvas is clipped. Shapes and fills replace pixels including alpha. Text blends
over existing pixels. To layer translucent shapes, draw them on a transparent
canvas and use `blit`.

- `c:clip(x, y, w, h)` sets the write rectangle, intersected with the canvas.
  Width and height can also be zero for an empty clip. `c:clip()` resets it.
  Clipping affects all subsequent edits, including effects. Reads, exports and
  constructors ignore it. Blur and outline can sample outside the clip.
- `c:fill([rgb [, alpha]])` fills the clip or clears it to transparent black.
  `c:flood(x, y, rgb [, alpha])` replaces the four-connected region of identical
  RGBA pixels at the seed, staying within the clip.
- `c:point(x, y, rgb [, alpha])` writes one pixel.
  `c:line(x1, y1, x2, y2, rgb [, alpha])` includes both endpoints. Reversing the
  endpoints covers exactly the same pixels.
- `c:rect(x, y, w, h, rgb [, alpha [, outline]])` and
  `c:circle(x, y, radius, rgb [, alpha [, outline]])` draw a filled rectangle or
  disk. Pass `true` for a one-pixel border. The integer radius ranges from 0
  through 65,535.
- `c:arc(x, y, radius, start, sweep, rgb [, alpha [, segments]])` draws a
  one-pixel arc centered at `x, y`, including both endpoints. Angles are finite
  radians measured clockwise from the positive x-axis. Sweep up to one turn in
  either direction. A negative sweep goes counterclockwise and zero draws
  nothing. The radius can be fractional from 0 through 65,535. The canvas
  chooses a segment count based on arc size. Set it to an integer from 1 through
  65,535 to join equally spaced points with straight lines. For example,
  `c:arc(32, 32, 24, 0, 2*math.pi, 0xffffff, nil, 6)` outlines a hexagon.
- `c:diamond(x, y, rx, ry, angle, rgb [, alpha [, outline]])` draws a filled
  diamond centered at `x, y` or a one-pixel border with `outline` set to `true`.
  The horizontal and vertical radii before rotation can be fractional from 0
  through 65,535. Rotate clockwise by `angle` in finite radians. The canvas
  rounds each rotated radius vector to the nearest pixel and reflects it across
  the center to place the opposite vertex.
- `c:text(x, y, text, rgb [, alpha])` uses the built-in 5 × 7 pixel font in 6 ×
  8 cells. Supply NUL-free UTF-8. Printable ASCII uses uppercase shapes, newline
  starts a new row and other characters become question marks.
- `c:label(x, y, layout, rgb [, alpha])` rasterizes a
  [layout](#unicode-text-and-fields) at its logical origin, including
  [game fonts](#game-fonts) from PNG, TrueType and OpenType assets. Use the same
  coordinate limits and local callbacks as for `text.layout`. Font availability
  and shaping depend on the viewer. Draw a reusable label once into a canvas to
  avoid shaping or rasterizing on every frame.

### Cutting and composing

- `c:crop(x, y, w, h)` returns an independent copy of an in-bounds rectangle.
  `c:resize(w, h)` returns a new canvas sampled at destination pixel centers
  with nearest-neighbor scaling.
- `c:transform(mode)` returns a new canvas. Use `"flip_x"` to reverse columns,
  `"flip_y"` to reverse rows, `"cw"` or `"ccw"` for a quarter turn clockwise or
  counterclockwise, or `"half"` to rotate 180 degrees.
- `dst:blit(src, x, y [, opacity [, mode [, sx, sy, w, h]]])` places the source
  canvas at the destination origin `x, y`. Supply all four trailing arguments to
  copy just an in-bounds source rectangle. Overlapping copies within one canvas
  read the original pixels. The destination clip applies. Opacity scales source
  alpha before the operation.
  - `"over"` (default) composites source over destination, preserving partial
    alpha. Fully transparent source pixels leave the destination unchanged.
  - `"copy"` replaces RGBA, including transparent pixels.
  - `"mask"` multiplies destination alpha by source alpha. `"erase"` multiplies
    it by the inverse. Both keep destination RGB and affect only the overlap.

### Generation and effects

- `c:gradient(first, last [, horizontal])` writes an opaque RGB gradient from
  top to bottom or, with `true`, left to right. A single row or column along the
  gradient uses the first color.
- `c:noise(seed, spacing [, octaves [, dx [, dy]]])` writes opaque grayscale
  value noise. Use a [seed](#random-draws-and-child-seeds) and integer spacing
  from 1 through 65,535 pixels. Request 1 to 16 octaves (default 1). Each
  additional layer halves the weight and halves the spacing rounded down,
  stopping before zero. Offsets default to zero. All offset pixel coordinates
  must fit signed 32-bit integers. Offset adjacent chunks by their world origins
  for continuous noise.
- `c:ramp(colors [, dither])` maps luma to a dark-to-light array of 2 through
  256 RGB colors, preserving alpha. Use consecutive integer keys from 1 and pass
  `true` for ordered 4 × 4 Bayer dithering. `c:luma_mask()` multiplies alpha by
  luma, so black clears and white preserves coverage. Both use RGB weights 77,
  150 and 29 divided by 256.
- `c:hsv(degrees [, saturation [, value]])` rotates hue by an integer from −360
  through 360 degrees. Saturation and brightness multipliers range from 0
  through 16 and default to 1. The resulting channels clamp at full scale. Alpha
  stays unchanged.
- `c:outline(rgb [, alpha])` colors transparent pixels with a nontransparent
  neighbor above, below, left or right. Each pass grows the silhouette by one
  pixel.
- `dst:blur(radius [, src])` applies a square box blur with integer radius 0
  through 127. It averages only in-bounds samples and weights RGB by alpha to
  avoid color bleeding from transparent pixels. Supply a canvas of the same size
  to read from it directly, ignoring its clip and leaving it unchanged. Only the
  destination clip is written. Omit `src` or pass `dst` to blur in place. Radius
  zero copies RGBA exactly or does nothing in place. Scratch space holds column
  sums. Only in-place blur needs up to `radius + 1` extra output rows.

For example, cut a noisy tile into a disk and reuse it in the UI.

```lua
local tile, mask = canvas.new(48, 48), canvas.new(48, 48)
tile:noise(73, 12, 4)
tile:ramp({0x162040, 0x367484, 0x92c55c, 0xffeba8}, true)
mask:circle(24, 24, 21, 0xffffff)
tile:blit(mask, 0, 0, nil, "mask")
tile:outline(0x111228)

function window.on_draw(f, ui)
    ui.image(8, 8, tile, 96, 96)
end
```

## Assets and props

The host can create immutable images and prop definitions throughout play. See
[the Grove game](demos/grove/init.lua) for a working example. The
[default demo](demos/default/init.lua) uses these same handles for shared PNG
files, generated images, placements and map layers.

### Managing texture lifetimes

- `asset.image(pixels, width, height [, name [, shared]])` copies indexed bytes
  into a new image and returns a handle. Supply exactly one byte per cell in
  row-major order, either zero or a
  [paint color](#byte-arrays-and-indexed-textures). Each dimension is 1 to
  65,535. A private image can use the full rectangle if the pixel data fits in
  Lua and memory is available. Shared images hold up to 65,536 pixels.
- `asset.image_load(path [, name [, shared]])` creates a handle from a PNG with
  the same path and decoding rules as `texture.read`. The dimensions must fit
  `asset.image`.
- `asset.publish(name, handle)` assigns a free name to a live anonymous image or
  prop. It returns nothing. Release the name with `asset.unpublish` before
  assigning a new one.
- `image:pixels()` returns a copy as `pixels, width, height`.
- `asset.find_image(name)` and `asset.find_prop(name)` return a fresh handle or
  `nil` if the name is absent or refers to the other type.
- `asset.unpublish(name)` drops the name and returns true if it existed. You can
  reuse the name immediately. Existing handles keep the old version.
- `image:release()` and `prop:release()` drop that handle. Repeated release is
  harmless. Using a released handle raises a Lua error. Lua also releases
  unreachable handles during garbage collection.

Images and prop definitions share a growing pool of reusable slots and a
namespace separate from the shared texture catalog. Names are unique,
case-sensitive, nonempty strings without NUL. Omit a name for an anonymous
asset. A name owns a reference until unpublished. A slot becomes reusable when
its name and last handle are gone. Definitions, queued commands, placements and
map layers keep their own copies or references. Releasing a handle leaves placed
props intact.

Set the optional boolean `shared` to true to also register a named image in the
[presentation catalog](#texture-catalog) at startup. Shared names must fit the
catalog's 63-byte name field. The catalog then owns a reference for the session.
A handle and its published name can be released independently of that reference.
Pass handles directly to props and world bindings. The default is a private
image. For moving props with at least 64 cells the engine can transmit private
art once per viewer and reuse a versioned slot. Smaller images and overflow
travel as inline ink. Both forms permit immediate handle reuse.

Release temporary handles explicitly in loops. Invalid data, duplicate names,
allocation failure and attempts to manage assets on clients raise Lua errors.

[Quilt](demos/quilt/init.lua) reuses one prop definition for every square. On
each edit the host passes a new private image to `world.spawn` and immediately
releases the handle. A topic per square keeps the instance ID for replacement
and the original pixel string for players who want to copy the design.

### Defining a prop

`asset.prop(options)` returns a handle to a new prop definition. Pass a plain
table with these optional fields. Unknown fields raise a Lua error.

- `name` — Publish for lookup with `asset.find_prop`.
- `image` — Image handle or shared texture name. Defaults to bare material.
- `mask` — Image handle or shared texture name. Nonzero pixels occupy cells.
  Defaults to a rectangle.
- `width`, `height` — Size in cells. Defaults to mask size, then image size.
  Supply both if neither is present.
- `sample` — `"stretch"` (default) or `"tile"` for the image. The mask always
  scales to fit.
- `pivot` — `"center"` (default) or `"bottom_center"` at the last row.
- `anchor` — `"none"` (default) or `"bottom"` to fix fragments containing root
  cells.
- `layer` — `"foreground"` (default) or `"background"`.
- `material` — `"wood"` (default) or `"rock"`. Both accept Paint and Spray on
  visible surfaces. Only wood burns.
- `collider` — `"mask"` (default) or `"circle"` for a square bounding box.
- `spin` — Boolean, default false. Apply a seeded initial angular velocity.
  Incompatible with a bottom anchor.
- `resistant` — Boolean controlling damage resistance. Defaults to true with a
  fuse and false otherwise. It blocks carving and direct cuts.
- `damage_group` — Integer from 0 (default, ungrouped) to 255 for shared
  [damage rules](#damage-events). All fragments inherit the group.
- `liquid` — `"water"`, `"blood"`, `"oil"` or `"random"` for a seeded choice.
  Supply exactly one of `volume` (1 to 65,535 cells) and `fill` (1 to 255 cells
  per occupied mask pixel). The occupied pixel count after scaling times `fill`
  must fit in 65,535.
- `fuse` — Set 1 to 255 active ticks for an explosive. Incompatible with
  anchoring and liquids. `radius` controls the crater in cells (default 28,
  maximum 251). `reach` controls the shock wave (default 80, maximum 255, at
  least four beyond the crater). Zero selects the defaults.
- `speed` — Launch speed from 1 to 21 cells per tick for a 9 × 3 projectile.
  Supply an image and keep the right-center tip occupied. Set `attach` to stick
  on impact and `burning` to ignite targets. Both are booleans defaulting to
  false. In flight the sprite uses the same mask and sampling mode as the landed
  prop. Burning shots display light gray (`l`) as orange flame and emit sparks
  from those pixels. Projectiles exclude anchors, initial spin and liquid
  storage.

A prop can span up to 255 cells on either axis with at most 2,048 cells in its
bounding box. For larger source images, set the prop dimensions explicitly. Its
scaled mask must occupy at least one cell, including a bottom-row cell if
anchored. See [the demo definitions](demos/default/props.lua).

### Placement and projectiles

The host registers these bindings through the end of `game.on_world`. Late
calls, duplicate IDs, incompatible or released props and invalid arguments raise
Lua errors. Bindings retain their images.

- `asset.bind_placement(id, prop [, allow_background])` returns the supplied
  integer ID (64 through 254). Bind one non-projectile definition per ID. Set
  `allow_background` to true to allow a foreground prop to be placed on the
  background layer as well. It defaults to false. A private mask publishes a
  shared copy named `preview-ID`. If the mask exceeds 65,536 pixels, the copy
  uses the prop's dimensions. Leave this name and catalog space free. Both roles
  use the same IDs in player samples and previews. Lua chooses how to group
  sizes, label buttons and assign shortcuts. See
  [the demo definitions](demos/default/tools.lua).
- `asset.bind_projectile(prop)` binds a projectile with a positive speed to
  `"shoot_arrow"` or, with `burning = true`, `"shoot_fire_arrow"`. It returns
  nothing. Each operation supports one binding. An unbound operation produces no
  shot.

### World setup

The host can configure these options through the end of `game.on_world`. Invalid
values and late changes raise Lua errors.

- Assign `world.layout = {initial = {0, 0, 832, 896}}` to set the starting area
  once. Each area is a plain array `{x, y, width, height}` in cells inside the
  3,200 × 1,152 starting grid. Loading covers whole intersecting chunks. The
  example shows the default area. An optional `delayed` area in the same table
  applies with `--slow-chunks` and defaults to `initial`. Neither area requires
  a character. Reading `world.layout` returns a copy of both areas after
  assignment, or `nil` before assignment and on clients. Modifying the copy has
  no effect.
- Assign a plain table to `asset.presentation` to update the presentation
  options. `spray_width` and `spray_height` are odd integers from 1 to 255
  (defaults 13 and 11). `parallax_x` and `parallax_y` divide camera motion by
  integers from 2 to 255 (defaults 4 and 2). `flash_hold` is 1 to 255 ticks per
  frame (default 2). Omitted values retain the current settings. On the host,
  read the effective values through fields such as
  `asset.presentation.flash_hold`. The fields are read-only. Joining clients
  read `nil` for `asset.presentation` and cannot assign it.
- Assign a nonempty gameplay revision string to `game.rules_version` without
  NUL. The field is initially `nil`. Change it when changing callback behavior,
  map generation or the format of persistent script data. The recording and
  checkpoint rules include this revision, the callback set, world layout,
  placement physics, projectile definitions, the initial map layers, their
  source pixels and map groups.

### Gameplay callbacks

Assign optional functions by the end of `game.on_world` on the host and
`game.on_role` on a client. Assigning a different type except `nil`, or changing
a callback later, raises an error. Gameplay callbacks run in the launch
directory. Return values are ignored. An uncaught error is logged and stops the
session. Keep host decisions deterministic during live play and replay. Avoid
window state, Lua collection timing and the order of table keys.

For example, run a rain shower for 30 ticks. One tick is 1/60 second.

```lua
game.name = "Rain"

function game.on_role(role)
    if role ~= "host" then return end
    function game.on_start()
        local rain = timer.every(5, function()
            world.spawn_material("water", 320, 450, 3)
        end)
        timer.after(30, function()
            timer.cancel(rain)
        end)
    end
end
```

The following callbacks run in order, including in headless processes.

1. `game.on_start()` runs once before the first simulation tick on the host
   (time zero), or on receipt of the first complete view on a joining client.
1. `game.on_player_join(slot)` and `game.on_player_leave(slot)` report changes
   in ascending slot order. Initially every lobby member joins, including the
   local slot. A leave removes the slot from queries before calling Lua. Slots
   can be reused. Hosts compare membership at tick boundaries. Clients compare
   consecutive views, which may skip short connections. Losing sight of a
   character or receiving no movement samples leaves membership unchanged.
1. The host delivers [input requests](#client-and-host-messages) in ascending
   sender slot order, starting with local requests from slot zero. The client
   delivers host messages. Each source preserves send order.
1. On the host, `world.on_prop(instance, event, fragments)` delivers the
   previous tick's scripted prop events in simulation order. The event is
   `"fractured"` or `"exploded"`. The count gives the number of surviving
   fragments. The principal fragment keeps the instance identifier.
1. On the host, due [timers](#tick-timers) run, then `game.on_tick(tick)` runs
   before simulation, starting at `"1"`. On the client, `game.on_view(tick)`
   runs for each confirmed view, including the first. Use it for local controls
   or UI. Ticks are unsigned decimal strings. Predictions and redraws never
   trigger these callbacks.
1. `game.on_stop()` runs once at shutdown after successful start. Use it for
   cleanup or logging. The live queries, commands, state and timers below are
   unavailable during stop. Closing the session does not synthesize leave
   events.

The special `--regions` benchmark runs its own station simulation without host
gameplay callbacks. The read-only benchmark clients cannot submit controls or
send messages.

In [Halves](demos/halves/init.lua), `world.cut` removes one row from vase `i`.
The host waits for `world.on_prop` to report a fracture, then measures both
pieces with `world.props{group=i}`. Both fragments inherit the vase's damage
group, though only one keeps its instance ID.

### Client and host messages

Run `make run DEMO=messages` in two terminals to see the
[host and client](demos/messages/init.lua) exchange greetings, broadcasts and
replies. Press **P** to send a local request with one window.

Send named events from live gameplay callbacks, including start, membership,
messages and host timers. A topic is a string of 1 to 255 bytes without NUL.
Each send immediately copies one [serializable Lua value](#data-serialization)
and returns nothing. An explicit `nil` arrives as `data.null`.

- A client calls `net.send_host(topic, value)`.
- The host calls `net.send_client(slot, topic, value)` to reach one client, or
  `net.broadcast(topic, value)` to reach all current remote members.

Assign `net.on_message[topic] = handler` during setup, through `game.on_world`
on the host or `game.on_role` on a client. Each module can register its own
topics. For simple names you can write `net.on_message.hello = greet`. The host
calls `handler(slot, value)` and a client calls `handler(value)`. Read the same
field at any time for the registered function or `nil` if absent. Each Lua state
allows one handler per topic. Duplicate registrations, late assignments, invalid
topics and non-function handlers (including `nil`) raise errors.

For topics without a registered handler, the host calls
`net.on_client_message(slot, topic, value)` and clients call
`net.on_host_message(topic, value)` if defined. Missing handlers ignore events.
All handlers receive decoded values and run in delivery order. Return values are
ignored. See the [team color example](#public-state).

The connection supplies the sender slot. Validate the topic, payload and the
player's permissions on the host before acting. A target must be a current
remote lobby member (1 through 4), including spectators. Slot zero represents
the host’s local player. Broadcasting to an empty lobby succeeds.

Joining clients can also call `net.send_host` directly from `window.on_event`,
`window.on_motion` and `window.on_sample` when `editable` is true. For example,
request a team view on a key press as in the [cursor test](tests/ui/init.lua).

```lua
function window.on_event(e)
    if e.editable and e.slot > 0 and e.kind == "key_down"
       and not e.repeated and e.key == "T" then
        net.send_host("select", "team")
    end
end
```

The engine copies the message immediately and sends it with the next confirmed
view acknowledgment, even if the game has no `game.on_view` callback. Requests
from input arrive first, followed by requests made during that view's gameplay
callbacks. Both share the same per-view limits. A stalled connection can fill
the batch. Invalid messages and overflow raise errors at the call that failed
and leave earlier messages queued. Read-only input and drawing callbacks cannot
call `net.send_host`.

An editable host can use the same function in `window.on_event`,
`window.on_motion` and `window.on_sample` if the game registers a host message
handler. The host queues the request for the next tick with sender slot zero.
The host records this batch with the remote requests and delivers it before
them. Local requests go directly into the host's 65,535-byte queue for that
tick. With a one-byte topic, a single string can hold 65,528 bytes. Try the
[chat demo](demos/chat/init.lua) for a room transcript shared through
[public state](#public-state).

The host handles requests at the next tick after receipt. The client handles
replies with the next delivered view, before `game.on_view`, so local UI and
controls can react to confirmed host decisions. Skipping views preserves the
order and contents of queued events. Several host ticks can contribute to a
single view. Include a tick or request ID in your payload when you need one.

A successful send queues an event. Delivery requires the connection to stay open
and the receiver to keep advancing. Disconnecting clears unprocessed requests
and undelivered events for that connection. A reused slot can belong to another
player. For delayed replies, track the connection in your script and invalidate
pending requests on leave. Host callbacks run again on replay with the recorded
requests.

Count three extra bytes per event plus its topic and encoded payload. For
network messages, each destination has an 8,192-byte buffer per host tick or
client view. With a one-byte topic, one message can carry 8,188 encoded bytes,
including the binary header. A string then holds up to 8,185 bytes. Broadcasts
share the targeted budget for each recipient. If any destination is full, the
broadcast fails for all. Several acknowledgments from one client can arrive
before the same host tick. In either direction, a backlog exceeding 65,535
encoded bytes disconnects that client. Wrong roles, calls outside the supported
callbacks, invalid arguments and exceeding a send budget raise Lua errors. An
uncaught error stops the session and discards the batch.

### Public state

The host publishes a value to all clients by assigning a field on `net.topic`.
For example, a host gameplay callback can publish two players' health and read
one player's value immediately.

```lua
net.topic.hp = {A = 10, B = 100}
local health = net.topic.hp.A
```

Here `hp` is the topic and `A` is a field of its value. Use `net.topic[name]`
for dynamic names or names containing punctuation. For example,
`net.topic["hp.A"]` addresses a separate topic named `"hp.A"`. Names are strings
of 1 to 255 bytes without NUL. You can save `local topics = net.topic` during
setup and use `topics.hp` inside callbacks. Assigning to `net.topic` itself or
iterating over it with `pairs` raises an error.

- Read topics in live gameplay callbacks, host damage and map handlers,
  `window.on_event`, `window.on_motion`, `window.on_sample`,
  `window.on_characters`, `window.on_preview` or `window.on_draw`. The store
  starts empty. A missing topic returns `nil`. Input and drawing see the latest
  committed state on the host and the latest confirmed view on a client.
- Assign a [serializable value](#data-serialization) in host gameplay callbacks,
  map callbacks and damage handlers. The engine copies the value immediately.
  Assign `nil` to delete a topic or `data.null` to store a null.
- Each read decodes an independent value. An assignment such as
  `net.topic.hp.A = 9` only edits a temporary copy. Read the table once, update
  the fields you need and assign the whole table back.

```lua
local hp = net.topic.hp
hp.A = hp.A - 1
net.topic.hp = hp
```

An update sends the whole changed topic. Group fields that change together. For
values that change independently, consider one topic per player, such as
`net.topic["hp." .. slot]`.

For UI that reads the same topic each frame, call `net.topic_reader(name)` once
to create a local reader. Call the returned function without arguments in
`window.on_event`, `window.on_motion`, `window.on_sample`,
`window.on_characters`, `window.on_preview` or `window.on_draw`. It returns the
value (or `nil` if absent) and a boolean. The boolean is true on the first call
and whenever the underlying record changes, including deletion. Receiving a full
snapshot can also refresh an identical value. Invalid topics, unexpected
arguments and reads outside these callbacks raise errors.

```lua
local read_score = net.topic_reader("score")
local label

function window.on_draw(f, ui)
    local score, changed = read_score()
    if changed then label = text.layout("Score " .. (score or 0)) end
    ui.label(16, 16, label, 0xffffff)
end
```

An unchanged read skips decoding and returns the same Lua object. Treat it as
read-only. Local edits persist in that reader until it refreshes and never
affect other readers or the public store. Use `net.topic[name]` for an
independent copy. Each reader keeps its latest encoded record and decoded value
alive until it refreshes or Lua collects the reader.

The public store grows with your data. Its snapshot length must fit an unsigned
32-bit integer. Count five header bytes per topic plus the name and encoded
value. Invalid names, unsupported values, excess size, client writes, writes
from finalizers during a pending read and access in the wrong phase raise Lua
errors.

In multiplayer, each compressed view must fit one reliable ENet packet. Allow
space for the world and messages as well as the topics. A large snapshot can fit
in memory but fail to compress enough for delivery, disconnecting the viewer.
Check the first view with all topics present when testing large games.

Later host callbacks in the same tick see pending writes immediately. The host
commits all topics together after a successful tick. Each client gets every
topic with its first view, including late joiners. Subsequent views deliver
changed topics and deletions before any callbacks for that view. Several writes
may collapse into one update. Publishing a topic never calls a message handler,
even if a message uses the same name. Use [messages](#client-and-host-messages)
for individual events and [script state](#script-state) for private data.

For example, a team module can handle votes and publish the selected color for
the HUD. Other modules can use their own topics.

```lua
game.name = "Team colors"

function game.on_role(role)
    if role == "host" then
        net.on_message["team.vote"] = function(slot, vote)
            if type(vote) ~= "table" then return end
            if vote.color ~= "blue" and vote.color ~= "gold" then return end
            net.topic.team = {color = vote.color, chosen_by = slot}
        end
    else
        function game.on_start()
            net.send_host("team.vote", {color = "blue"})
        end
    end
end

function window.on_draw(f, ui)
    local team = net.topic.team
    if team then ui.text(8, 8, "Team " .. team.color, 0xffffff) end
end
```

The [default damage module](demos/default/damage.lua) stores damage and respawn
time in one topic per player. The HUD uses a separate `net.topic_reader` for
each slot. The [chat demo](demos/chat/init.lua) uses a single reader for the
shared transcript.

### Tick timers

Schedule timers from host gameplay callbacks, including other timers. Clients
can skip ticks and use `game.on_view` for local updates. All delays and periods
are integer tick counts from 1 through 2^53 − 1.

- `timer.after(delay, callback)` returns a numeric timer ID. The function runs
  once at the scheduling tick plus `delay`.
- `timer.every(period, callback)` returns a numeric timer ID. The first call
  happens after one period, then repeats at that interval.
- Both call `callback(id, tick)` with the ID and a decimal tick string. Equal
  deadlines run in scheduling order. Repeats are rescheduled just before their
  callback. In the example above the cancellation was scheduled first for tick
  30, so the last drop falls on tick 25.
- `timer.cancel(id)` returns true when it removes a timer. A repeating callback
  can cancel itself. Cancellation also works on a later callback due this tick.
  Completed one-shots, already cancelled and unknown IDs return false.

Use positive, exact integer IDs below 2^53 only within the current session. Bad
arguments, deadline overflow, allocation failure or exceeding 65,535 live timers
raise errors. A session can allocate at most 2^37 − 1 timer IDs. Repeating a
timer keeps its ID. A repeat ends if its next deadline would overflow the 64-bit
clock. The engine retains callbacks until completion, cancellation or shutdown.
Replays rebuild timers by executing the same code. In-memory checkpoints cannot
capture Lua closures. Capture and restore fail while timers are live.

### Low-priority work

In [Reservoirs](demos/reservoirs/init.lua) the host calls `world.count_material`
for one tank per tick. An [active zone](#keeping-world-zones-active) keeps the
water moving in all four tanks.

Use `timer.work_slice(ready, limit [, round])` in a live host gameplay callback
to spread recurring work across ticks. Pass a dense array of integer job IDs
from 0 through 63 and an integer limit from 0 through 2^53 − 1. Repeated IDs
count once. A limit of 64 or more selects every ready ID. The function returns a
new array of up to `limit` distinct IDs in ascending order. An empty array or a
zero limit gives an empty result. Invalid arguments and calls outside live host
gameplay raise Lua errors.

For example, run two of three water outlets each tick. Give each outlet a stable
ID and keep its position in Lua.

```lua
local outlets = {[0] = 300, [1] = 320, [2] = 340}
local ready = {0, 1, 2}

function game.on_tick()
    for _, id in ipairs(timer.work_slice(ready, 2)) do
        world.spawn_material("water", outlets[id], 450)
    end
end
```

The round defaults to the current tick (zero during `game.on_start`). To use
your own cadence, pass a round using the same numbers or decimal strings as
[`game.seed`](#settings). Selection starts at zero-based position
`(round * limit) % count` in the sorted distinct IDs and wraps at the end. For
the outlets above, ticks 1, 2 and 3 return `{0, 2}`, `{1, 2}` and `{0, 1}`.
Consecutive rounds give each job equal service over a full cycle when the set
and limit stay fixed.

Each call has its own limit. The script owns the ready array and runs the jobs.
Calling again with the same inputs in the same tick gives the same selection.
For one-shot work, remove completed jobs from your array and keep pending IDs in
[script state](#script-state) if they need to survive a checkpoint.

### Lobby, characters and controls

In [Courier](demos/courier/init.lua) the host reads each runner's jump request
and supplies the direction of travel. With `--demo` it checks the cell ahead of
the runner to time each jump.

`net.lobby` exposes read-only fields on both roles. You can save
`local lobby = net.lobby` at startup. Each field reflects the current value when
read. Assigning fields or iterating with `pairs` raises an error.

- `role` (`"host"` or `"client"`), `capacity` (5 slots), `hz` (60 ticks per
  second) and `chunk_size` (64 cells) are available from startup.
- Read the local `slot`, member `count`, current `tick` (a decimal string) and
  resolved `seed` (a decimal string on the host, `nil` on clients) in live
  gameplay callbacks. Reading these fields outside live callbacks raises an
  error.

Use the following fields and function in live gameplay callbacks on either role.
Slots are integers from 0 (host, including a headless host) to 4. You can save
`local player, input = world.player, world.input` at startup and index them by
slot during callbacks. Invalid slots, access outside live callbacks and attempts
to control unavailable slots raise errors. Each read returns a fresh copy.
Editing the copy has no effect on the game.

- `world.players()` returns a one-based array of all members in slot order,
  including spectators. Read `world.player[slot]` for one member or `nil` for a
  vacant slot. Assigning to a player slot raises an error. Every member has
  `slot`. A spawned character known to this process also has top-left world
  coordinates `x`, `y` in cells, `vx`, `vy` in cells per tick and booleans
  `grounded`, `burning`, `flying`, `swimming`, `facing_left`. Positive Y points
  down. A client always receives its own spawned character's position, even when
  the camera is elsewhere. Other members may lack a position if their character
  is absent or outside the view.
- Read `world.input[slot]` for just the member's `input` table, or `nil` if the
  slot is vacant or has no sample. The host sees the current sealed sample
  including any Lua replacements. Clients see only the confirmed sample fields
  sent for this view. A hidden cursor omits coordinates on clients.
- Assign `world.input[slot] = sample` to supply controls. On the host this
  replaces the member's entire sample for the upcoming step. The last assignment
  wins, including over human actions. Send movement each tick to sustain it.
  Input alone never creates a character. An interactive client can write only
  its local slot. The last held sample supplies the next send. Each tap enters
  the numbered action queue in assignment order, with retries and host
  validation. An unavailable controller or a full queue (32 unconfirmed taps)
  raises a Lua error.

Assign a plain table. Invalid assignments, including `nil`, unknown fields and
conflicting controls, raise an error and leave the previous sample intact.
`window.press` and `window.on_sample` use the same fields. Use `window.press`
for taps and return held controls from `window.on_sample`. Return `nil` from
`window.on_sample` to send only queued presses.

Omitted controls are false. Coordinates are signed 32-bit world cells,
restricted to the room in fixed-grid host sessions.

- `left`, `right`, `up`, `down` and `hide_cursor` are booleans. Opposite
  directions conflict. `x` and `y` set the pointer (default 0, 0). Integer
  `radius` is 1 through 255 (default 6).
- `op` defaults to `"idle"`. Hold `"fill"` with `material` set to `"sand"`,
  `"water"`, `"rock"`, `"wood"`, `"oil"` or `"blood"`. Other held operations are
  `"ignite"`, `"erase"`, `"paint"` and `"drag"`. Use `tap = true` for a single
  application. Idle and drag reject taps.
- Discrete operations require `tap = true` (the default for these operations).
  Use `"cut"` (radius 16), `"dig"` (underfoot), `"jump"`, `"toggle_flight"`,
  `"grab"`, `"toss"`, `"kick"`, `"spray"`, `"paint_end"`, `"custom"`,
  `"shoot_arrow"`, `"shoot_fire_arrow"` or `"place"`. Placement requires `prop`
  set to a bound ID. Set `background = true` only if the binding permits it.
  Radius does not select the prop. Supply `material` only for fills and `prop`
  only for placements. A `"custom"` tap carries no built-in action. Read
  `p.input.op` in the host script to handle it. It uses the same numbering,
  retries and recording as other taps. Clients pause movement prediction at the
  tap until the host confirms it.

```lua
function game.on_tick(tick)
    local p = world.player[0]
    if tick == "1" then
        world.place_player(0, 317, 571)
        world.input[0] = {op = "toggle_flight"}
    elseif p and p.flying then
        world.input[0] = {right = true, up = true}
    end
end
```

### Placing and removing characters

Lobby members start without characters. Live host callbacks can load and inspect
the world before placing any characters. The host script decides when and where
to place each character. Disconnecting clears the departing character
automatically.

- `world.place_player(slot, x, y)` creates a character or moves the existing
  one. Use the top-left cell of its 6 × 10 body. Moving releases grips and
  clears velocity, grounding and swimming. It preserves facing, flight and
  burning. The character can act and move during that tick. Placement activates
  the area even without input. Send a sample such as `world.input[slot] = {}`
  each tick to keep the area active beyond the two-second grace period.
  Placement does not require loaded or clear terrain.
- `world.remove_player(slot)` removes the character and leaves the member in the
  lobby. Removing an absent character is harmless. Remove and then place to
  create a fresh character.
- `world.player_fits(x, y)` checks the whole rectangle. It returns `nil` if any
  covered chunk is unavailable, `false` for rock, wood, sand or foreground prop
  coverage, and `true` otherwise. It checks live and sleeping props. Generated
  foreground props awaiting installation reserve their full bounds. Players,
  background props, liquids and fire do not block this test. Use `world.cell`
  for additional checks such as avoiding fire.

All three functions require a live host callback. Coordinates must be integers
and the whole rectangle must fit within signed 32-bit cells or the fixed room.
Invalid arguments and vacant slots raise errors. Placement and removal return
nothing. The last request for each slot takes effect after successful callbacks
and before the simulation chooses grids and applies input. Reads during the
callbacks still see the previous state, including for terrain and props.

For example, try a seeded starting column for the host and search upward for
space. Request the chunks at the four corners of the body and retry on a later
tick if they are still loading.

```lua
function game.on_tick()
    if world.player[0].x then return end
    local x = 900 + rng.random_int(net.lobby.seed, 0, 64)
    for y = 512, 448, -1 do
        local fits = world.player_fits(x, y)
        if fits == nil then
            for _, left in ipairs({x, x + 5}) do
                world.chunk_request(left, y)
                world.chunk_request(left, y + 9)
            end
            return
        elseif fits then
            world.place_player(0, x, y)
            return
        end
    end
end
```

### Keeping world zones active

Use a zone to keep a farm or machine running even when every character leaves.
Call these functions from live host gameplay callbacks.

- `world.add_active_zone(x, y, width, height)` returns a positive integer ID.
  Supply the integer coordinates of the top-left cell and positive integer
  dimensions in cells. In a signed world, every cell must fit in signed 32-bit
  coordinates. In a fixed room, the rectangle must stay inside the room.
- `world.remove_active_zone(id)` returns true if it removed that zone and false
  for an unknown or already removed ID. IDs are positive integers below 2^53 and
  are never reused within a session.

The host rounds the rectangle out to whole 64 × 64 chunks without adding a view
margin. Each loaded chunk advances once per tick, even where zones and player
views overlap. Zone edits do not count toward the 256 world commands per tick.
The host requests missing terrain automatically. Large areas can load over
multiple ticks. Wait until a later tick and check `world.chunk` before placing
anything there.

Large or distant zones can require additional simulation grids, increasing host
memory and CPU use. As with separated players, liquids and moving props stop at
boundaries between grids. Removing a zone lets uncovered chunks pause after the
usual two-second grace period. An unneeded grid can go into sleeping storage
immediately.

Invalid arguments, calls outside live host callbacks, exhausted IDs and failure
to allocate zone storage raise Lua errors. Failure to allocate a simulation grid
stops the session. The upcoming step uses all zone edits made during the
callback pass. If a callback fails, the host discards those edits and the IDs
they issued. Zones and their IDs survive fixed-room checkpoints. Save the IDs
you need in `game.state` when using checkpoints.

For example, keep a farm active for one minute of simulation time.

```lua
function game.on_role(role)
    if role ~= "host" then return end
    function game.on_start()
        local farm = world.add_active_zone(128, 448, 192, 128)
        timer.after(60 * net.lobby.hz, function()
            world.remove_active_zone(farm)
        end)
    end
end
```

### Reading the loaded world

Read terrain and props during live callbacks. Hosts read the last completed
simulation state across all grids and completed chunks in sleeping storage.
Clients read the current confirmed live area, excluding loading placeholders,
the stale prefetch ring and local predictions. Queries never request terrain or
wake a solver. World cell coordinates must be signed 32-bit integers. Invalid
inputs and reads outside live callbacks raise errors.

Two local conversions also work during setup on either role.

- `world.material_name(byte)` decodes a raw byte. Values 0 through 8 mean air,
  rock, wood, sand, water, blood, oil, fuse and ember. Values 9 through 38 are
  smoke and 39 through 98 are fire, including their remaining lifetimes. Other
  values raise errors.
- `world.material_byte(name)` returns the byte used to create that material.
  Smoke and fire start at full lifetime (38 and 98). Unknown names raise errors.
  [Survey](demos/survey/init.lua) uses these bytes to count oil and water in a
  single `world.cells` result.

Use the following queries to read the loaded world.

- `world.cell(x, y)` returns the material name and raw byte, or `nil` if
  unavailable.
- `world.chunks()` returns an array of loaded chunk origins as `{x=..., y=...}`
  in world cells. Use the coordinates as keys if retaining a list. Order can
  change as the grids move.
- `world.chunk(x, y)` returns `bytes, left, top` for the chunk containing that
  cell or `nil` if unavailable. The copied binary string has 64 × 64 material
  bytes in row-major order. Read one with
  `bytes:byte(1 + (y - top) * 64 + x - left)`. The host sees terrain with props
  separate. The client sees the composite material plane, including foreground
  props and visible airborne drops.
- `world.cells(x, y, width, height)` copies a rectangle starting at its top-left
  cell, even across chunk boundaries. It returns a row-major string of material
  bytes with the same contents as `world.chunk`. Read the cell at offset
  `dx, dy` with `bytes:byte(1 + dy * width + dx)`.
- `world.count_material(name, x, y, width, height)` counts matching cells in
  that rectangle without copying the bytes into Lua. For example,
  `world.count_material("water", x, y, 64, 128)` measures a tank in
  [Reservoirs](demos/reservoirs/init.lua). The names `"smoke"` and `"fire"`
  match all remaining lifetimes. Unknown names raise errors.
- Both rectangle queries return `nil` if any chunk is unavailable. A count of
  zero means the entire area was available and no cells matched. Width and
  height must be positive integers, the area must fit a signed 32-bit integer
  and the last cell must fit the world coordinate range. Invalid rectangles
  raise errors.
- On the host `world.props()` returns an array of pieces, including generated,
  player-placed and frozen pieces. Each has world origin `x`, `y`, original
  `width` and `height` in cells, `pixels`, `material`, `damage_group`, rotation
  `sine` and `cosine`, `vx` and `vy` in meters per second, `omega` in radians
  per second, `liquid`, remaining `volume`, `fuse` ticks and flags `awake`,
  `enabled`, `frozen`, `anchored`, `background` and `temporary`. Scripted pieces
  have an `instance` string. Pieces in a solver also have an opaque `ref` valid
  for that tick's callbacks only.
- On the host, use `world.props{group=1}` to return only pieces with
  `damage_group = 1`, including frozen pieces and fragments. The filter uses the
  same plain `{group=N}` table as [damage handlers](#damage-events). Groups must
  be integers from 1 through 255. Invalid filters and filtering on a client
  raise errors.
- On clients `world.props()` returns only visible prop coverage, grouped by
  chunk. Each entry contains the origin `x`, `y` and a 4,096-byte `mask` indexed
  like `world.chunk`. Bits 0, 1 and 2 indicate foreground, background and
  pickable pixels. Empty chunks are omitted. The stream carries no solver
  identities or hidden body data.

### Requesting chunks

`world.chunk_request(x, y)` takes signed 32-bit world cell coordinates during a
live gameplay callback. It targets the 64 × 64 chunk containing that cell.
Invalid coordinates and calls outside live callbacks raise Lua errors.

On the host it returns true for an available or pending chunk, or queues a load
and returns true. Requests use the normal load schedule. Only a new request
counts toward the host world command limit. Repeating a request for the same
chunk costs no extra commands. A bounded room returns false for coordinates
outside the room. In a signed world a chunk can finish in sleeping storage. Its
terrain can be read there, and generated props wait for a grid to own their
footprint. Use `world.chunk(x, y)` in a later callback to check availability.

For a new request in `game.on_tick` at tick 1, the host normally generates and
installs the chunk during tick 2. The first `game.on_tick` that can read it is
tick 3. With `--slow-chunks`, the delay is 180–240 ticks. For a
[group](#scripted-landmarks), the earliest due request brings in all its
members.

On clients it returns true if the chunk is available in the confirmed live view
and false otherwise. The network protocol streams chunks around the player's
view and has no explicit chunk request.

[Survey](demos/survey/init.lua) requests a vertical stack of four chunks without
moving a character or camera. A timer calls `world.cells(x, top, 8, 256)` each
tick. Once all four chunks are available, the timer publishes the core sample
and cancels itself.

### Host world commands

Live host callbacks share a limit of 256 world commands per tick. The host
applies them in order before player actions. Reads see committed world data
throughout the callback pass. An uncaught error discards queued commands. Wrong
roles, invalid arguments, expired references and queue overflow raise errors.
Coordinates use signed 32-bit world cells. Placement targets loaded cells in the
current simulation grids. It skips occupied locations, loading tiles and chunks
in sleeping storage.

- `world.spawn_material(name, x, y [, radius])` fills empty terrain in a disk.
  Integer radius ranges from 0 (default, one cell) to 2,147,483,647. Use a
  lowercase [material name](#reading-the-loaded-world). Air clears terrain while
  leaving prop masks intact.
- `world.cut(x, y, radius)` cuts a disk through terrain and props on both
  layers, respecting cut resistance. Use an integer radius from 0 to
  2,147,483,647. It requires no player or placement binding.
- `world.spawn(prop, x, y [, image])` queues a placement. An optional image
  handle or shared texture name replaces the skin. It returns a decimal instance
  string even if placement is blocked.
- `world.apply_force(target, fx, fy)` applies a center force for one tick as an
  impulse of force divided by 60. Supply finite components in newtons within the
  range of a 32-bit float. The solver limits speed to 80 meters per second. Pass
  an instance or a current piece's `ref`. Missing, disabled, frozen or anchored
  targets are skipped.
- `world.destroy(instance)` removes the principal piece, even in sleeping
  storage. Missing instances are harmless.

Only `world.spawn` returns a value among these commands. See
[Salvage](demos/salvage/init.lua) for a magnet that applies a force to each
crate by its current `ref` and removes delivered crates by instance ID.

### Damage events

The host controls both what counts as a hit and what happens on a hit. All
sources and handlers start empty. There is no engine health counter. For a
damage HUD, blood effect and respawn countdown, see the
[default demo](demos/default/damage.lua). The
[archery gallery](demos/gallery/init.lua) uses a group handler to score arrow
hits and `world.on_prop` to replace the target after it explodes.

This example uses one byte of script state per player so hit points survive
checkpoints. It assumes a clear spawn area and rounds fractional damage up.
Impacts chip props. Arrows chip props except those with `damage_group = 7`.

```lua
function game.on_world(seed)
    local function set_hp(slot, hp)
        local bytes = game.state
        if bytes == "" then bytes = string.rep("\0", 5) end
        game.state = bytes:sub(1, slot) .. string.char(hp) .. bytes:sub(slot + 2)
    end

    function game.on_player_join(slot)
        set_hp(slot, 10)
        world.place_player(slot, 50 + 12 * slot, 60)
    end

    world.damage_sources.players = {"fall", "kick", "impact"}
    function world.damage_handlers.players(e)
        local hp = game.state:byte(e.slot + 1)
        set_hp(e.slot, math.max(0, hp - math.ceil(e.amount)))
        world.particle("blood", e.x, e.y, 2, -3)
    end

    world.damage_sources.props = {"impact", "arrow"}
    world.damage_handlers[{group=7}] = function(e)
        if e.kind == "arrow" then return false end
    end
    world.damage_handlers.props = "carve"

    function game.on_tick()
        local hp = game.state
        for _, p in ipairs(world.players()) do
            if p.x and hp:byte(p.slot + 1) == 0 then
                world.remove_player(p.slot)
            end
        end
    end
end
```

Read and assign damage rules during host setup through `game.on_world` or from
live host gameplay callbacks. Index each field by scope. A scope is `"players"`,
`"props"`, a numeric slot from 0 to 4, a nonzero decimal instance string from
`world.spawn`, or a table `{group=N}` matching a prop's `damage_group` from 1 to
255\. A slot rule lasts across connections. Clear it on leave if appropriate.
Instance rules follow the principal fragment. Clear unused rules when removing
instances. As with other Lua objects, rebuild runtime rules and private data
from [script state](#script-state) when using checkpoints.

- Assign one name or a dense array of names to `world.damage_sources[scope]`.
  The most specific list wins. Assign `{}` to disable all built-in sources at
  that scope or `nil` to inherit again. A read returns `nil` for inheritance or
  a fresh array of the selected names in the order shown below, without
  duplicates.
- Assign one function, a native handler or a dense array of handlers to
  `world.damage_handlers[scope]`. Assign `{}` or `nil` to clear the chain. A
  read returns `nil` for no handlers, the handler itself for one, or a fresh
  array in execution order for several. A chain consisting only of `"carve"`
  reads as `"carve"`.
- For players the slot runs before `"players"`. For props the instance runs
  first, followed by the group and then `"props"`. Each function receives the
  same event table. Return `false` to stop the remaining chain, or `true` or
  nothing to continue. Changes to the table are visible to later functions.
- The native prop handler `"carve"` requests removal of one occupied pixel from
  the target after the chain succeeds. It respects `resistant` and uses the
  original hit, regardless of table edits or amount. Repeating it on the same
  pixel has no extra effect. Returning `false` after it keeps the request.

Use plain arrays without metatables. Assignments copy the array. Editing a
source or handler list in Lua has no effect until you assign it back. Invalid
assignments raise errors and preserve the previous rule.

Choose built-in sources by what the target experiences.

| Source     | Player                 | Prop                              |
| ---------- | ---------------------- | --------------------------------- |
| `"kick"`   | Kicked by a player     | Kicked on either layer            |
| `"fall"`   | Hard landing           | Unavailable                       |
| `"arrow"`  | Struck by an arrow     | Foreground hit                    |
| `"impact"` | Hit by a fast prop     | Hard collision                    |
| `"burn"`   | Per tick while burning | Per expiring fire pixel           |
| `"blast"`  | Unavailable            | Per pixel center in a bomb crater |

A hard landing on a prop can report a fall to the player and an impact to the
prop. The player receives no second hit from that contact. An intact expired
fire pixel cools to wood. For frequent pixel events a chain with only `"carve"`
runs entirely in C.

Movement, impulses, ignition, extinguishing, fuse countdowns, exploding shells,
terrain craters and explicit edits such as Cut and Erase work independently of
these rules. A burning arrow can produce both an arrow hit and a burn in the
same tick. Choose how to count them in Lua.

Each event has `kind`, `amount` (1 for built-ins), `manual` (boolean), `tick`
(decimal string), and integer world cell `x`, `y`. Falls use the feet, player
burns use the center and prop impacts use the struck pixel. Arrow events also
have a boolean `burning`.

- `target` is `"player"` with `slot`, or `"prop"` with `piece`, `group` (zero if
  ungrouped) and optional `instance`. Piece numbers are local to the current
  solver. Use an instance string for persistent identity.
- `source_slot` identifies a kicker, shooter or player striking a prop.
  `source_piece` and optional `source_instance` identify a prop striking a
  player or an exploding shell. Unattributed contacts omit the source.

In a live host gameplay callback, `world.damage(target, event)` queues a
[world command](#host-world-commands) and returns nothing. For example,
`world.damage(0, {kind="cold", amount=2, source=1})` dispatches to slot 0 even
when all built-in sources are disabled. Pass a numeric slot, decimal prop
instance string or current piece `ref`. The plain event table requires a
nonempty `kind` string without NUL. Optional fields are finite nonnegative
`amount` (default 1), `source` (slot or instance) and a pair of signed 32-bit
world cell coordinates `x`, `y`. By default the hit uses the player center or
the occupied pixel nearest the prop's center of mass. An explicit cell outside
the mask cannot carve. Missing targets, frozen props and coordinates outside the
target grid are skipped. The command uses the rules in effect after gameplay
callbacks and runs in command order before character removals and placements. It
can target a prop spawned earlier in the same command pass.

[Spillway](demos/spillway/init.lua) sends a row of manual hits to a tank. Its
group handler returns `false` at the supports. Elsewhere along the bottom edge,
the `"carve"` handler opens holes that let the liquid drip out.

Damage handlers run synchronously on the host, including during replay. They can
read and write `game.state` and `net.topic` and use pure helpers. Live queries,
timers, rule changes, recursive hits and other world commands are unavailable
during a handler. Save decisions for `game.on_tick` to act on. Invalid
arguments, scopes, source names, handler return types and calls in the wrong
phase or role raise Lua errors. Uncaught errors stop the session before the tick
is published.

Only in a damage handler, `world.particle(material, x, y, vx, vy)` creates a
single airborne unit of `"sand"`, `"water"`, `"blood"` or `"oil"`. Use signed
32-bit world cell coordinates and integer velocities from −128 to 127 cells per
tick on each axis, positive down. Gravity adds one cell per tick to the vertical
velocity while it is below 8. It returns true on success or false if the target
grid cannot accept the particle, including an unavailable cell or full queue.

### Script state

In host gameplay callbacks, map callbacks and damage handlers, read `game.state`
for the current binary string, initially empty. Assign `game.state = bytes` to
replace it or `game.state = ""` to clear it. The string must fit in Lua and its
byte count must fit the unsigned 32-bit checkpoint field. Subsequent callbacks
in the same tick can read the pending value. Invalid data, allocation failure
and access outside these callbacks raise errors. The host commits the final
state and replica once all grids complete the tick. An uncaught callback error
discards both pending values.

Use this string for state that must survive an in-memory session checkpoint.
[Grove](demos/grove/init.lua) stores the instance ID of a temporary tree.
[Sonar](demos/sonar/init.lua) stores a hidden beacon's coordinates with
`data.binary_encode` and shares the answer only when the round ends.

Checkpoints carry these bytes, the public replica, lobby membership, active
zones, the zone and timer ID sequences and pending prop events. Restore resumes
after startup. It discards the previous tick's outgoing events. Live timers and
queued input requests prevent checkpoint capture and restore. Recreate private
Lua objects from your own data as needed. The VM, arbitrary globals and Lua
handles have process-local lifetimes. Recordings check the checkpointed script
state, messages and live timer count on every tick.

## Map generation

The host generates terrain on the main thread. Clients receive the resulting
world through their views. Omit the generator for empty terrain. For a fixed
map, put a PNG beside `init.lua` and load it in one call.

```lua
game.name = "Grotto"

function game.on_world()
    world.map_generator("grotto.png")
end
```

The top left pixel lands at world cell (0, 0). Each pixel with alpha 128 or
higher makes one rock cell painted with the nearest palette color. Lower alpha
leaves the underlying terrain unchanged. The rest of the world stays empty, and
players can move beyond the image edges. To use pixels drawn in Lua, pass a live
[image handle](#managing-texture-lifetimes).

### Layer order and replacement

`world.map_generator(source [, groups])` accepts a game-relative PNG path, a
live image handle or a dense array of plain layer tables. It returns nothing.
The host can call it during setup through `game.on_world`, then from live host
[gameplay callbacks](#gameplay-callbacks). Each call replaces the whole plan.
Use an empty array to generate air. All layers are optional.

```lua
local function configure(deep)
    local bridge = asset.image(texture.rows({"wwwwww", "w....w"}, "."))
    world.map_generator {
        {kind="landscape", surface=530, amplitude=36, scale=100, ink="m"},
        {kind="caves", y=600, scale=42, threshold=deep and 155 or 105},
        {kind="dungeon", x=-384, y=768, width=768, height=384, passage=16},
        {kind="fill", x=96, y=480, width=192, height=32, material="air"},
        {kind="image", x=98, y=510, source=bridge, material="wood"},
    }
    bridge:release()
end

function game.on_world()
    configure(false)
end

function game.on_start()
    timer.after(600, function() configure(true) end)
end
```

The engine validates and copies the plan immediately, retains images and prop
definitions and keeps references to Lua functions. Editing the source tables
later has no effect. Invalid fields, arguments, groups, files, roles or phases
and allocation failures raise Lua errors and leave the previous plan in place.

Generation starts with empty cells and applies intersecting layers in array
order. Later writes win. Replacement affects only chunks generated afterward,
including requests still waiting for their due tick. Installed chunks, edits and
sleeping terrain keep their contents. A checkpoint saves terrain and pending
props. The active plan belongs to the game. To restore a dynamic plan in another
game instance, save its parameters in [script state](#script-state) and reapply
them in the first gameplay callback. Bump `game.rules_version` when changing Lua
logic or captured data.

### Layer fields

Each layer needs a `kind`. Optional bounds use signed 32-bit world cell origins
`x`, `y` and positive integer sizes `width`, `height`. The last cell must also
fit a signed 32-bit coordinate. Native writes clip to this rectangle. An omitted
axis spans the world. A size alone starts at zero and an origin alone extends to
the positive limit. Images and reservoirs use the defaults below. The optional
boolean `station` selects only the scripted `--regions` benchmark stations when
true or only ordinary worlds when false. Omit it for both.

Material names are `"air"`, `"rock"`, `"wood"`, `"sand"`, `"water"`, `"blood"`,
`"oil"`, `"fuse"`, `"ember"`, `"smoke"` and `"fire"`. A fill or procedural layer
can set `material` and an optional single
[paint byte](#byte-arrays-and-indexed-textures) `ink` for rock or wood.
Replacing a cell clears its previous paint.

- `"fill"` writes a solid rectangle of the chosen material, default rock.
- `"image"` requires `source`, a PNG path or image handle. PNG files use
  [the image loader](#reading-and-processing-images) and private image size
  limits. Source offsets `src_x`, `src_y` are nonnegative integers. Both offsets
  and both destination coordinates default to zero. The size defaults to the
  remaining image and must fit it. One source pixel covers one cell. Nonzero
  bytes select `material` (default rock) unless overridden by `palette`, a plain
  table mapping single paint bytes to material names. For example,
  `palette={g="wood", C="water", N="air"}` sets timber, pools and cutouts. Rock
  and wood keep the pixel's paint.
- `"landscape"` fills rock at and below a smooth seeded height line. Set the
  signed world `surface` (512), displacement `amplitude` (48, range 0–65535) and
  horizontal noise spacing `scale` (128, range 4–65535).
- `"caves"` replaces cells with air where smooth two-dimensional noise falls
  below `threshold` (128, range 0–256). Set lattice spacing `scale` (48, range
  4–65535). Choose a different material to deposit pockets of ore or liquid. The
  optional `fade` distance (0–65535 cells, default 0) tapers the threshold
  linearly from zero at the outermost cells of the layer to its full value that
  many cells inward. The nearest edge controls the taper, even across chunk
  boundaries. A narrow region may never reach full strength. With no fade,
  threshold zero writes nothing and 256 writes everywhere. To join biomes,
  overlap their regions, deposit both sets of minerals, then carve both sets of
  caves through the result.
- `"dungeon"` builds rock vaults with open rooms, horizontal passages and
  vertical shafts. Set the square room spacing `scale` (96, range 48–1024) and
  `passage` width (14, range 4 through the integer part of `scale / 3`).
- `"building"` places a wooden house with a pitched roof in each plot above the
  signed world baseline `surface` (512). Set plot width `scale` (96, range
  48–1024) and maximum `floors` (3, range 1–32). Each floor is 26 cells high.
- `"reservoir"` cuts an arched clearing and a rock-lined basin into the previous
  layers. The top-left corner defaults to (0, 0). Set `width` (128, range
  16–65535) and `height` (64, range 24–65535). The fill starts one third of the
  way down, rounded down. Its `material` can be water (default), blood, oil or
  sand. The optional `ink` paints the rock lining. Set `sand` to replace up to
  that many cells of fill at the foot of each column with loose grains (default
  0, maximum half the height, rounded down). Later layers can breach the lining.
- `"scatter"` takes a live [prop](#defining-a-prop) handle in `prop` and tries
  to place at most one copy per intersecting 64 × 64 tile. Set `chance` to the
  percentage of tiles to try (0–100, default 100). The prop must fit in 64 × 63
  cells. Each attempt samples up to 12 columns for a rock or wood floor under
  the center, with air throughout the bounding box and support beneath at least
  one occupied bottom pixel. The box and floor must fit inside both the layer
  and tile. Unsuitable sites are skipped. The engine checks for conflicts again
  at installation, as for `chunk:spawn`. Put this layer after the terrain it
  depends on.

All numeric fields above are integers in cells unless noted. Procedural layers
take an optional `seed` in the same format as `game.seed` (default 0). Each
samples `rng.seed_word(map_seed, seed)`. The landscape, cave, dungeon and
building grids align to world zero. A reservoir uses its own bounds. Scatter
samples by world tile origin. Use matching seeds and scales for related strata
or different seeds to vary features.

For example, add a pond with a sandy bed and scatter ferns on the surrounding
ground. [Depths](demos/depths/world.lua) also scatters
[biome props](demos/depths/props.lua) in caves and buildings.

```lua
local leaves = asset.image(texture.rows({"g.g.g", ".VgV.", "..v.."}, "."))
local fern = asset.prop {image=leaves, mask=leaves, anchor="bottom", layer="background"}
world.map_generator {
    {kind="landscape", surface=538, amplitude=10, ink="g"},
    {kind="reservoir", x=180, y=510, width=210, height=90, sand=6, ink="d"},
    {kind="scatter", prop=fern, y=480, height=96, chance=60},
}
fern:release()
leaves:release()
```

### Scripted landmarks

A `"lua"` layer requires a `generate` function. Its bounds select which chunks
or groups trigger the function. It can edit the **entire** matching chunk or
group, including cells outside those bounds. Without bounds it runs on every
generation. Native layers never need a Lua call.

```lua
local visits = 0
local function hall(chunk, x, y, seed, width, height, group, map_seed, station)
    visits = visits + 1
    chunk:fill("air", 4, 4, width - 8, height - 8)
    chunk:fill("wood", 32, 48, 64, 4)
end

function game.on_world()
    world.map_generator({
        {kind="fill", y=512},
        {kind="lua", x=128, y=640, width=128, height=64, generate=hall},
    }, {{x=128, y=640, columns=2, rows=1}})
end
```

Optional `groups` are a dense array of disjoint rectangles declared during
setup. Each has tile-aligned signed cell coordinates `x`, `y` (default zero) and
positive integer tile counts `columns`, `rows` (default one). Dimensions in
cells and all coordinates must fit signed 32-bit integers. Groups stay fixed
during play, so omit the second argument on runtime replacement. Requesting any
member generates the whole rectangle together, including at startup. Budget
roughly 20 KiB per tile plus props and callback work.

The host generates independent chunks before groups. Among chunks due on the
same tick, older requests take priority. For requests from the same tick, the
host visits each simulation grid in turn, scanning tiles row by row from the top
left, then handles requests outside the grids. Groups follow in declaration
order. Within each chunk or group, each matching Lua layer runs once in layer
order.

The function receives the chunk, its top left world coordinates, the decimal
string `rng.seed_xy(map_seed, x, y)`, width and height in cells, one-based group
index, decimal map seed and a station benchmark boolean. Independent chunks have
size 64 × 64 and group zero. The engine ignores return values. See the
[castle](demos/default/map/castle.lua) for cross-tile drawing.

Generation shares the host's Lua state, globals, closures, assets and module
cache. Require modules during setup. The starting area runs before
`game.on_start`. Later generation runs after host gameplay callbacks and before
simulation on the due tick. Use [script state](#script-state),
[public topics](#public-state), helpers and asset APIs in either phase. Live
world queries, gameplay commands, timers and plan changes require a gameplay
callback. Avoid display timing and shared random streams in generation.

Chunk methods use integer cell coordinates relative to the top left, starting at
zero. The handle expires when the callback returns, even on error.

- `chunk:fill(material, x, y, width, height)` replaces a nonempty rectangle
  inside the chunk and clears its paint.
- `chunk:material(x, y)` returns the material name at an in-bounds cell.
- `chunk:stamp(image, x, y)` copies nonzero paint from an image handle or shared
  texture name onto rock and wood. The image may extend outside the chunk if it
  overlaps it.
- `chunk:paint(pixels, x, y, width, height)` applies indexed paint in row-major
  order. The nonempty rectangle must fit in the chunk. It skips zero bytes and
  cells other than rock and wood.
- `chunk:spawn(prop, x, y [, image [, sample [, scope]]])` queues a live prop
  handle with an optional replacement image handle or shared texture name. Its
  pivot must be inside the chunk. The optional unsigned seed sample controls
  randomized contents. It defaults to a draw using the pivot tile's seed and
  zero-based placement index there. Leave `scope` unset for all playable worlds
  or use `"endless"` for signed streaming worlds. The host tries each placement
  in order when its whole footprint is loaded. Live edits and earlier occupied
  placements win.

Only `material` returns a value. Invalid arguments, expired chunks and
allocation failures raise Lua errors. Uncaught errors discard the batch and stop
startup or play. Generated paint and detached props survive the release of their
source handles.

## Texture catalog

The catalog starts empty and lives as long as the Lua state. You can use the
texture functions in `init.lua`, modules, callbacks and later handlers. Register
static images in `game.on_role` as soon as the role is `"host"`. Solo games,
headless servers and replays also take this branch. Joining clients receive
images on demand from the host. They can inspect their local cache while
transfers are in progress.

The demo [loads fixed images](demos/default/assets/init.lua) in `game.on_role`
and [generates grain and sky tiles](demos/default/assets/procedural.lua) and
[explosion frames](demos/default/assets/flash.lua) in `game.on_world`. This
example also creates a variant from a file.

```lua
game.name = "Paint"

function game.on_role(role)
    if role ~= "host" then return end

    texture.load("spray", "assets/spray.png")
    texture.binding.spray = "spray"

    local pixels, w, h = texture.read("assets/spray.png")
    local small = texture.resize(pixels, w, h, 6, 5)
    local id = texture.add("small", small, 6, 5)

    game.log("info", "Small stamp", texture.info(id))
end

function game.on_world(seed)
    local moss = rng.seed_word(seed, 10)
    local pixels = rng.random_grid(moss, 0, 0, 16, 16, "ggJ")
    texture.add("moss", pixels, 16, 16)
end
```

### Reading and processing images

These functions work locally on either role. They use the same
[indexed pixel strings](#byte-arrays-and-indexed-textures) as `texture.resize`,
`texture.crop` and `data.bytes_map`.

- `texture.read(path)` returns `pixels, width, height` without changing the
  catalog. Pass a nonempty relative path to a regular PNG file inside the game
  directory, for example `"assets/fir.png"`. Absolute paths, NUL bytes, empty
  components, `..` and symbolic links are rejected. The result uses
  [byte grid dimensions](#byte-arrays-and-indexed-textures). You can crop or
  resize a large PNG before registering an image. Allow four bytes per pixel for
  temporary RGBA storage in Lua. Invalid paths, read failures, invalid PNG files
  and allocation failures raise Lua errors.
- `texture.index(rgb [, alpha])` maps an integer `0xRRGGBB` and optional integer
  alpha from 0 to 255 (default 255) to one palette byte as a number. PNG
  decoding uses the same rule. Alpha below 128 maps to transparent zero.
  Otherwise the nearest paint color wins by squared RGB distance, with ties
  going to the lowest palette index. Use `string.char` to pack indices into a
  pixel string.

### Registering and removing images

The host registers shared images during startup through the end of
`game.on_world`. The catalog holds 4,096 live images with up to 65,536 pixels
each. Dimensions follow the same rules as
[dynamic assets](#managing-texture-lifetimes). Shared names are unique,
case-sensitive strings of 1 to 63 bytes without NUL. Registration returns an
automatically assigned presentation ID. Use the name for lookup and binding. IDs
have no gameplay meaning.

- `texture.add(name, pixels, width, height)` copies indexed pixels.
- `texture.load(name, path)` loads a PNG directly from native memory using the
  same rules as `texture.read`. The dimensions must fit the catalog.
- `texture.remove(key)` removes a startup image by name or ID and clears its
  role bindings. It returns false if absent and true on removal. A name can be
  reused. A retired ID stays reserved for this session. Removal fails if a live
  image handle, published asset, prop definition, placement or generator retains
  the image.

Invalid arguments, duplicate names, exhausted capacity, loading or allocation
failures, late changes and changes on clients raise Lua errors. The shared
catalog freezes after `game.on_world`. For repeated creation and removal during
play use [image handles](#managing-texture-lifetimes).

### Inspecting images

On either role, `key` can be a name or ID. Lookups return `nil` for missing
images, including images still in transit. Invalid arguments raise Lua errors.

- `texture.find(name)` returns the live ID.
- `texture.info(key)` returns `id, name, width, height`.
- `texture.get(key)` returns a copy as `pixels, width, height`. The string
  remains valid after removal.
- `texture.count()` returns the number of live images.
- `texture.at(position)` returns the same fields as `texture.info` for a
  one-based integer position from 1 to 2,147,483,647. Positions past the live
  count return `nil`. Removal moves the last entry into the gap.

### Network delivery

The host automatically sends images referenced by streamed tiles. Viewers
request missing preview, robe and sky images. The following helpers allow
explicit prefetch. Invalid arguments or use on the wrong role raise Lua errors.

- `texture.push(key [, slot])` asks the host to send a live image by ID or name
  to a connected remote slot (1 to 4). Zero or omission targets all current
  viewers. Returns true when accepted, including an empty broadcast. Returns
  false for a missing image, a disconnected target or an unavailable transport,
  including during startup before networking begins.
- `texture.request(id)` lets a client queue a numeric ID even before joining. It
  returns false for a retired ID or a view-local ID (0xf000 through 0xf07f) and
  true otherwise. Duplicate requests coalesce. Use `texture.info` to check
  arrival.

### World texture bindings

During host startup through `game.on_world`, assign a shared image handle, name
or ID to a field of `texture.binding`. For example, use
`texture.binding.robe = "cloak"` or `texture.binding.sky[1] = tile`. Assign
`nil` to clear a binding. On either role, reading a binding returns its ID or
`nil` when unbound. A client can know the ID before the image arrives. Unknown
roles, missing images, invalid sizes or indices, late assignments and writes on
clients raise Lua errors. See the
[demo bindings](demos/default/assets/init.lua).

| Field      | Use           | Sampling                              |
| ---------- | ------------- | ------------------------------------- |
| `spray`    | Spray stencil | Scales to the configured stencil size |
| `sky[i]`   | Sky           | Requires 240 × 240 per tile           |
| `robe`     | Player robe   | Scales to 11 × 12, facing right       |
| `flash[i]` | Explosion     | Requires 97 × 97 per frame            |

Sky tiles 1 through 18 fill six columns by three rows, left to right from the
top. Scaling samples the nearest source pixel at each destination cell center.
Zero leaves the underlying material or gradient visible. An absent stencil
leaves surfaces unchanged. Prop art and masks come from the definitions exported
to placements and generators.

In flight, an arrow uses `t` for feathers, `b` for the shaft and `S` for the
point. A burning arrow replaces metal edges (`l`) with flame. Other pixels keep
their original colors, as does the landed arrow. A blinking bomb keeps `#` as
its outline and flashes the other opaque pixels.

An explosion plays flash frames 1 through 15 in order, holding each frame for
two ticks by default. Transparent pixels and missing frames leave the scene
visible. The host sends visible explosion pixels with each view so clients can
display the effect immediately.

The robe uses palette bytes `#` for the outline, `C` for the player's color, `d`
for shadow and `S` for highlights. Other inks keep their palette colors. The
viewer mirrors and animates the robe and draws a solid player marker while the
image is missing.

[asset]: #assets-and-props
[canvas]: #editable-canvases
[data]: #data-serialization
[events]: #geometry-and-events
[frame]: #displayed-frame
[game]: #settings
[mathx]: #math
[net]: #client-and-host-messages
[net-events]: #client-and-host-messages
[rng]: #random-draws-and-child-seeds
[sample]: #sampling-player-controls
[text]: #unicode-text-and-fields
[texture]: #texture-catalog
[timer]: #tick-timers
[window]: #local-controls-and-drawing
[world]: #reading-the-loaded-world

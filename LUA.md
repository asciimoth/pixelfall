# Pixelfall Lua API

Start a [minimal game](#startup), look up a [namespace](#namespaces) or
[define materials](#defining-materials). See
[when callbacks run](#callback-execution). For debugging, see the
[Lua console](#lua-console) and [logging](#logging).

## Startup

A [minimal game](demos/minimal/init.lua) needs one line in `init.lua`.

```lua
game.name = "Minimal"
```

Each gameplay run loads the file once, including joining clients, headless games
and replays. Return nothing or `nil`. Missing files, invalid settings and
uncaught errors stop startup and are logged. Callbacks share that run's LuaJIT
state, globals, modules and closures until shutdown. See the
[runnable demos](demos/).

Only run trusted games. Scripts have the LuaJIT standard libraries and
[bundled modules](#bundled-lua-libraries). Budget CPU, memory and network use
even for valid calls. Load game modules during startup.

- `menu.lua`, `init.lua`, `game.on_role`, `game.on_world` and `window.on_open`
  run in the game directory. Relative paths in `io.open`, `dofile` and `require`
  start there. `package.path` is `./?.lua;./?/init.lua` and `package.cpath` is
  empty.
- Later callbacks, `--record` and `--replay` use the launch directory. Engine
  asset paths stay relative to the game directory.

**Keep exactly the same Lua files for play, replay and checkpoint restore.**
Pixelfall checks the declared rules and simulation results. You must preserve
the scripts, generator and dependencies. Keep host decisions independent of the
display, wall clock, garbage collection and table iteration order.

## Namespaces

These globals (including `menu` for menu games only) are available in the
[console](#lua-console). Use them without `require`.

| Namespace | Reference                            | Example                  |
| --------- | ------------------------------------ | ------------------------ |
| [menu]    | Launch options and admission         | `menu.start()`           |
| [game]    | [Settings], [callbacks], [state]     | `game.on_tick`           |
| [window]  | [Options], [input], [camera], [UI]   | `window.on_draw`         |
| [world]   | [Players], [edits], [damage], [maps] | `world.cell(x, y)`       |
| [net]     | [Lobby], [messages], [public state]  | `net.lobby.tick`         |
| [timer]   | [Tick timers], [low-priority work]   | `timer.after(60, fn)`    |
| [asset]   | [Images], [props], [presentation]    | `asset.image_load(path)` |
| [texture] | [Pixels], [catalog], [bindings]      | `texture.get(name)`      |
| [canvas]  | [Creation], [shapes], [effects]      | `canvas.new(32, 32)`     |
| [text]    | [Fonts], [layouts], [templates]      | `text.layout("Hello")`   |
| [data]    | [Serialization], [byte arrays]       | `data.json_encode(t)`    |
| [rng]     | [Seeds and draws][rng], [noise]      | `rng.random(seed, 0)`    |
| [mathx]   | Clamp, interpolate and truncate      | `mathx.clamp(x, 0, 1)`   |

Avoid shadowing these names. Replacing a namespace can break callback lookup
during setup. `getmetatable(window)` returns the protected namespace name
`"window"`.

### Conventions

Brackets in signatures mark optional arguments. Arrays are dense and one-based
unless stated otherwise. Plain tables have no metatable. Functions return no
values unless specified. Invalid arguments, unknown or read-only field
assignments, wrong roles or phases and allocation failures raise Lua errors.
Uncaught callback errors are logged and end the session.

## Menus and admission

Set `"menu": true` in `game.json` for a pre-world stage. Add `"coop": true`
independently to allow networking. Both default to false. A menu game starts
offline unless launched with `--host` or `--join`. `--solo` disables networking
for this process. The host and client must agree on the menu name (the
`game.json` name up to 255 bytes, otherwise `Pixelfall`). Admission also checks
the gameplay name and material catalog when opening the stream.

The application runs `menu.lua` in the game directory on every entry. Omit it to
use the [built-in screen](src/menu.lua). A custom menu can install its own
window callbacks and use the regular UI, text, canvas and input helpers. No
world, gameplay timers or simulation callbacks run here. Both endpoints run
their own menu for local input and display. Read `menu.info()` for the current
role. During the menu, `net.lobby` has no live gameplay context.

The menu receives `window.on_open`, local events with editing disabled and
`window.on_draw(f, ui)` on opening, input, exposure and lobby changes. The frame
has geometry, focus, time, `mode = "MENU"`, `slot = -1` and
`connecting = false`. World fields and the preview pass are unavailable. Keep
`window.refresh_on_draw` off to avoid continuous redraws.

Starting loads `init.lua` in a fresh Lua state on the host and each admitted
client. The host initializes a world with the selected menu seed. The native
window and lobby connection survive a return to the menu. Modules, globals,
assets, timers, queued input and world state belong to their individual runs.
Closing the window or returning true from an input handler exits the process.
Recording, replay and scripted benchmark scenes require a direct launch. With
`--direct`, the application loads `init.lua` without the menu or lobby. Use it
only for games that support running without the `menu` global, such as
[Pixelfall](demos/default/init.lua).

### Menu state and transitions

The following API is available in both scripts of a menu game. Invalid arguments
or phases raise errors unless otherwise specified. Options, shared state, local
data and requests use the [binary codec](#data-serialization) with a separate
4,096-byte limit per encoded value. Reads return independent copies. No data is
saved to disk.

- `menu.capacity` is 5. `menu.info()` returns a snapshot on either endpoint.
  `roles` maps occupied slots 0 through 4 to `"waiting"`, `"player"` or
  `"spectator"`. Slot 0 is the authority. Slots can be reused after disconnect.
  `slot` is the local number or −1 while connecting. `host` includes offline
  play. `link` is `"offline"`, `"host"`, `"connecting"` or `"client"`. Other
  fields are `name`, `coop`, `address`, `port`, optional local `notice`,
  `headless`, `in_menu`, `playing` (host has a running game), `mode` (empty
  before launch), `round` (launch count), `seed` (decimal string), `options`,
  `shared` and `saved`. A waiting peer can see the mode and roster without
  entering gameplay.
- `menu.modes(list)` declares supported modes during menu setup on either end.
  Supply a comma-separated string up to 255 bytes. Each identifier is 1–31 ASCII
  letters, digits, dots, underscores or hyphens. Default `"default"`.
  `menu.supports(slot, mode)` runs on the host and returns a boolean, false for
  an absent slot or unsupported mode.
- `menu.seed([value])` sets the idle host seed using the same formats as
  `game.seed`. Omit the value to reroll. Returns the decimal string. The first
  menu uses `--seed` or a random seed. The selection persists between rounds and
  takes precedence over `game.seed` in gameplay.
- `menu.start([mode [, options]])` requests launch in an idle host menu. The
  default mode is `"default"`. Compatible peers already waiting become players.
  Call `menu.assign` in the same callback to override the initial roles before
  anyone loads gameplay. New arrivals during play wait for explicit admission.
  Only admitted peers receive launch options.
- `menu.assign(slot, role)` runs on the host after requesting start or during
  gameplay. It returns false for a vacant slot, incompatible admission, an idle
  lobby or an attempt to put the host in waiting. Assigning `"waiting"` revokes
  the remote stream. Players and spectators receive game views and count as
  gameplay members. Spectators have no local edits or samples. The host drops
  their gameplay input and gameplay message payloads. Switching between player
  and spectator clears queued controls, predicted inputs and unsent gameplay
  requests while keeping the current view. Game scripts control avatar
  placement, removal and camera targets. Inspect `roles` for team and spectator
  policies.
- `menu.save(value)` on either side replaces local `saved` data across
  transitions. Pass `nil` to clear it. `menu.finish([value])` in gameplay
  optionally replaces that data and requests return after the callback. The host
  returns everyone to the same lobby. A client leaves the server and returns to
  a local menu. Losing a host or being kicked also restores a local menu in the
  viewer.
- `menu.publish(value)` replaces host `shared` data, or clears it for `nil`. It
  reaches the connected roster before launch and admitted peers during play. It
  clears at the end of the run. Use it for occasional lobby changes. Use
  gameplay topics for changes that must accompany a particular view.

### Connections and callbacks

- `menu.host(port)` or `menu.join(ip, port)` requests a server or client from an
  offline menu. Use a dotted decimal IPv4 string such as `"127.0.0.1"` and an
  integer port from 1 through 65535. Invalid addresses and ports raise errors
  before queuing a connection. `menu.leave()` stops hosting, cancels a
  connection attempt or leaves the lobby from the menu. These operations require
  coop and allow one outstanding action. Connection failures update `notice` in
  the viewer. A headless client exits with an error if the connection fails or
  the host rejects admission.
- `menu.info().servers` is a local array of up to 32 discovered lobbies in
  arrival order. Each entry contains a display `name`, an IPv4 `address` and a
  numeric game `port`. Call `menu.join(server.address, server.port)` after the
  user selects a lobby. Only offline coop menus browse. The array is empty
  during play and while connecting, hosting or connected. Announcements must
  match the local lobby protocol and game name. Entries expire after six seconds
  without a refresh. Changes trigger local `menu.on_change` and redraw.
- `menu.info().lobby_name` and `menu.info().advertise` report this process's
  host name setting and advertising preference on either endpoint. They default
  to the computer hostname (fallback `Pixelfall`) and true. The coop authority
  can call `menu.advertise(boolean)` before hosting, in the lobby or during
  play. It returns no values and raises an error for a guest, disabled coop or a
  non-boolean argument. The preference persists across runs. It controls
  announcements while hosting. It leaves offline browsing and manual joining
  available.
- `menu.kick(slot)` requests removal of a connected remote on the host. Absent
  remote slots are ignored. The player can reconnect.
- `menu.on_change(info)` runs on either endpoint at stage entry and when lobby
  changes are delivered, including membership, roles and published data. It
  receives a fresh snapshot. Updates can coalesce. Clients use it to update
  local UI. A host can admit or reject players here.
- `menu.request(value)` queues a non-nil request on a connected client,
  including a waiting member or spectator. Returns false if the previous request
  is still queued locally. Role changes can discard stale requests. The optional
  `menu.on_request(slot, value)` runs on the host. The transport supplies the
  sender slot. Validate the untrusted value and check the current role before
  acting. If a request starts a run, the host's initial gameplay
  `menu.on_change` can publish shared data before clients load `init.lua`. These
  callbacks have no live simulation context. Use ordinary gameplay callbacks for
  world edits.

### Built-in Lua helpers

For the default UI with no customization, see [Open Sky](demos/menu).
[Solar Relay](demos/arena/menu.lua) shows how to add launch choices.

```lua
-- menu.lua
menu.default {
    modes = {"campaign", "arena"},
    option = {label = "Lives", values = {1, 3, 5}},
    start = function(mode, lives)
        menu.start(mode, {lives = lives})
    end,
}
```

- `menu.default([config])` installs local window handlers during menu setup on
  both roles. Optional fields include a dense array of short mode identifiers
  `modes`, an initial `mode`, a `labels` map keyed by mode, `seed = false` to
  hide the seed, an RGB integer `accent` and a local `background(f, ui, info)`
  drawing callback. An `option` has a label and a nonempty array of displayable
  `values` and can set an initial `value`. Unmatched initial selections use the
  first item. Set `hint` to a short string or a host function `hint(mode, info)`
  returning text and an optional boolean. Returning false as the second result
  disables launch. The helper checks the hint when drawing the menu and when
  starting, including headless starts. The host's optional `start(mode, value)`
  callback receives the selected identifier and option (or nil) and decides
  whether to launch. By default the helper calls `menu.start(mode)`. A headless
  host tries the initial selections immediately. Clients wait for the host.
- `menu.fields([showSeed])` returns the local editor used by the built-in menu
  and [Pixelfall](demos/default/menu.lua). Use it in window callbacks on either
  endpoint. Pass false to skip the seed when tabbing between available inputs.
  Draw `fields.value(key)` for `"seed"`, `"address"` or `"port"`. Read `focus`
  (key or nil), `selected` (replace on typing) and `warning` (optional error
  text) on the returned object. Use `fields.edit(key)` to select a field.
  Switching fields first commits the previous draft. `fields.event(e)` consumes
  text, editing keys, Tab, clipboard shortcuts, Enter and Escape, returning true
  when handled. `fields.commit()` returns false on an invalid draft and keeps
  focus. It applies a valid seed to the idle host and stores a valid IPv4
  address or port locally. `fields.cancel()` discards the edit.
  `fields.reroll()` cancels editing and rolls a new host seed.
  `fields.connect(join)` commits and requests Join for true or Host for false,
  returning false on validation failure and true when requested. The same
  authority and connection requirements apply as for the underlying menu
  functions.
- `fields.lan(servers, x, y, width, add, joined)` draws one suggested lobby in
  an offline coop menu on the local machine. Pass `menu.info().servers` and a
  button function like `group.add(x, y, width, height, label, action)`. It
  returns false for an empty list, otherwise true. A second button cycles
  through multiple results. Selecting a lobby cancels editing, calls `menu.join`
  and then calls `joined()` to let the menu pause input. Callback and connection
  request errors propagate.
- `menu.controls([allowAdmission])` in `init.lua` wraps existing local input and
  draw handlers on both roles. F2 toggles the roster and Escape closes it or
  requests a return. The host can kick peers or promote spectators with Play. On
  the host the helper also wraps the existing `menu.on_change` callback to show
  the number of waiting peers beside F2. Pass false when Lua manages admission
  to hide the count and the manual Play and Watch buttons.
- `menu.buttons()` returns a local button group. Use `group.begin(f, ui)` in a
  draw callback to clear old hit boxes.
  `group.add(x, y, w, h, label, action [, accent])` draws and registers a button
  in logical pixels with an optional RGB accent. Use short ASCII labels. Long
  labels are shortened to fit. After adding buttons, set
  `window.cursor = group.cursor` to show a pointer over them and the default
  cursor elsewhere. `group.click(e)` from a local event handler runs the first
  matching left-click action with no arguments and returns true on a hit.

## Settings

Assign fields directly, as in the [default game](demos/default/init.lua). Setup
ends after [`game.on_role`](#role-callback) on clients and
[`game.on_world`](#world-callback) on hosts. Omit optional settings for
defaults.

### Game settings

Both roles finalize `game.name` and `game.seed` after `game.on_role`. Later
writes fail.

- `game.name` is required. Supply 1–255 bytes without NUL. The host disconnects
  clients whose names differ, including case.
- `game.seed` accepts an integer from 0 through 2^53 − 1 or an unsigned 64-bit
  decimal string (`"0"` through `"18446744073709551615"`). Direct launches use
  `--seed`, then this setting, then a random seed. Clients use the host's world.
  Replays use the recorded seed.
- `game.debug` is a read-only local boolean reflecting `--debug` (default
  false). Match it on replay if it affects simulation.

### World setup

Only the host can write these fields, through `game.on_world`.

- Set `world.layout = {initial = {0, 0, 832, 896}}` once to choose the starting
  area (default shown). Supply a plain `{x, y, width, height}` array inside the
  3,200 × 1,152 grid. Loading covers whole intersecting chunks even without
  characters. Optional `delayed` applies with `--slow-chunks` and defaults to
  `initial`. Reads return a copy of both areas or `nil` before assignment and on
  clients.
- Assign a plain table to `asset.presentation`. Omitted fields retain their
  values. `spray_width` and `spray_height` are odd integers 1–255 (defaults 13
  and 11). `parallax_x` and `parallax_y` divide camera movement by integers
  2–255 (defaults 4 and 2). `flash_hold` is 1–255 ticks per frame (default 2).
  Hosts read individual fields. Clients see `nil` for `asset.presentation`.
- `game.rules_version` starts as `nil`. Set a nonempty NUL-free revision string
  and change it with gameplay, generation or persistent data formats. Recording
  and checkpoint rules include this revision, callbacks, layout, placement
  physics, projectiles, initial map layers, source pixels and groups.

### Window settings

Both roles configure their own window. Assign `nil` to restore a default.
Invalid writes and failed live updates preserve the previous setting.

#### Fixed at startup

- `window.margin_top` and `window.margin_bottom` reserve nonnegative integer
  logical pixels (default 0). The initial height
  `2 * (window.margin_top + 384 + window.margin_bottom)` must fit a signed
  32-bit integer. The window system may reject large sizes.
- `window.render_world` (default true) enables world shading, preview, texture
  upload and avatars. With `false`, [chat](demos/chat/init.lua) draws over
  black. Simulation, camera, input, minimap and `window.on_draw` still work.
- `window.frame_details` (default false) includes players, pending input and
  region data in the [displayed frame][frame].
- `window.refresh_on_draw` (default false) sends a `"refresh"` event after each
  presentation, useful for stationary brushes over a moving view.
- `window.ime_ui` selects the input method editor (IME) interface. `"native"`
  (default) uses system UI, `"composition"` uses game-drawn preedit text with
  system candidates, and `"all"` lets the game draw both. Platform support
  varies.

#### Adjustable during play

- `window.title` takes a nonempty NUL-free string. The last value sets the
  initial title. Later writes update it immediately. `nil` displays the game
  name and reads back as `nil`. Headless processes store the value.
- `window.text_input` (boolean, default off) enables SDL text events. After
  setup change it only during [window input](#window-input) callbacks. Enabling
  it can open the system keyboard. Repeating a value preserves composition.
  Failure to enable at window creation stops startup. Headless games receive no
  text events.
- `window.debug_render` and `window.frame_metrics` are independent booleans
  (default false), also writable from the console. Metrics apply to new frames.
  The [overlay](#lua-console) shows host collisions on the latest verified frame
  or client movement prediction, independently of `game.debug`. Changes after
  snapshot selection apply next frame. It requires world rendering.

## Callback execution

Assign a function to each desired callback. Omit it or use `nil` to skip it,
except for [registered message handlers][messages]. Return values are ignored
unless specified. Solo games and replays run the simulation as hosts.

After `init.lua`, the [role](#role-callback), [world](#world-callback) and
[window](#window-callback) callbacks run once in that order where applicable.
[Gameplay callbacks][play] run before host simulation or on confirmed client
views. [Map and damage callbacks](#map-and-damage-callbacks) run on the host.
[Local callbacks](#local-callbacks) handle input and drawing independently.

### Role callback

`game.on_role(role)` runs on both roles, even headlessly, before settings are
finalized. `role` is `"host"` or `"client"`. An independent game runs as
`"host"`. With `--local` the process binding the loopback port hosts and
subsequent launches with `--local` try to join it. A client can configure its
window before the host accepts it.

```lua
function game.on_role(role)
    window.title = game.name .. " (" .. role .. ")"
end
```

### World callback

`game.on_world(seed)` runs only on the host, including headless runs, before the
window opens or simulation starts. Use it to set up [map layers][maps], [props]
and [shared textures][catalog]. Pass the resolved unsigned 64-bit decimal string
directly to the [seed helpers](#random-draws-and-child-seeds) to avoid rounding.
`game.seed` still holds the script's default. Clients can
[fetch generated textures](#network-delivery) from the host.

### Window callback

`window.on_open()` runs on either role after the local window opens and before
the main loop, possibly before join acceptance. Use it to load
[fonts](#game-fonts) and initialize local input.

### Gameplay callbacks

Register gameplay callbacks during [setup][settings]. They freeze after
`game.on_world` on hosts or `game.on_role` on clients.

**Live gameplay** includes the [shared callbacks](#shared-callback-order),
[host tick callbacks](#host-ticks) and [client view callbacks](#client-views).
Both roles can [query the world][terrain] during live gameplay, even headlessly.
Only the host can issue [world commands][edits].

The `--regions` benchmark uses its own station simulation without host gameplay
callbacks. Its read-only clients cannot send controls or messages.

#### Shared callback order

The host begins each tick and the client processes each confirmed view in this
order.

1. `game.on_start()` runs once at time zero on the host or on the first complete
   client view.
1. `game.on_player_join(slot)` and `game.on_player_leave(slot)` report
   membership changes in ascending slot order. Initially every member joins,
   including the local slot. Departures disappear from queries before Lua runs.
   Slots can be reused. Hosts compare tick boundaries. Clients compare views and
   can miss brief connections. Character visibility and input do not determine
   membership.
1. The host delivers [requests][messages] in sender slot order from zero.
   Clients deliver host messages. Each source preserves send order.
   `net.on_message[topic]` takes precedence over the host's
   `net.on_client_message` or the client's `net.on_host_message`.

#### Host ticks

After message delivery, the host runs three more steps before simulation.

1. `world.on_prop(instance, event, fragments)` reports the previous tick's
   scripted prop events in simulation order. `event` is `"fractured"` or
   `"exploded"`. `fragments` counts surviving rigid pieces. A prop that cracks
   into debris may report zero or one surviving piece. The principal fragment
   keeps the decimal instance ID. See [Halves](demos/halves/init.lua).
1. Due [timers][tick timers] run in scheduling order for equal deadlines.
1. `game.on_tick(tick)` receives the tick as an unsigned decimal string starting
   at `"1"`.

#### Client views

After message delivery, `game.on_view(tick)` runs for each confirmed view,
including the first. Use the host's confirmed tick (an unsigned decimal string)
to update controls and UI. Predictions and redraws never trigger this callback.

#### Shutdown

`game.on_stop()` runs once on either role after a successful start. Live access
to queries, commands, state and timers has ended. Shutdown adds no leave events.

### Map and damage callbacks

The host calls [map layer generators](#scripted-landmarks) when loading terrain
and [damage handlers][damage] when resolving hits. Both can update
[private script state][state] and [public topics][public state]. Neither has
live gameplay access. Defer queries, timers and commands to the next host tick.

### Local callbacks

Both roles process [local controls and drawing][window] so the UI can respond
between network updates. Only `window.on_sample` can run headlessly. The
callbacks in this table can change after setup. They can read
[public topics][public state] but have no live gameplay access.

| Callback                                   | When it runs                 |
| ------------------------------------------ | ---------------------------- |
| [`window.on_event(e)`][events]             | On each window event         |
| [`window.on_motion(x, y, dx, dy)`][events] | In place of motion events    |
| [`window.on_sample(s)`][sample]            | Each local input opportunity |
| [`window.on_characters`][camera]           | Viewer slot or spawn changes |
| [`window.on_preview(f, fx)`][frame]        | Before world upload          |
| [`window.on_draw(f, ui)`][frame]           | Before presentation          |

## Lobby, characters and controls

`net.lobby` is read-only on both roles. `pairs` raises an error. Save the object
at startup and read fields for current values.

- From startup, `role` is `"host"` or `"client"`, `capacity` is 5, `hz` is 60
  ticks per second and `chunk_size` is 64 cells.
- Live gameplay adds local `slot`, member `count`, decimal `tick` string and
  resolved `seed` (decimal string on host, `nil` on clients).

### Player state and input

During [live gameplay][play] on either role, index `world.player` and
`world.input` by integer slots 0 (host, even headless) through 4. Reads return
fresh copies.

- `world.players()` returns all members in slot order including spectators.
  Read-only `world.player[slot]` gives one member or `nil` for a vacancy.
  Members have `slot` and optional `input`. Known spawned characters add
  top-left world `x`, `y` in cells, `vx`, `vy` in cells per tick (Y down) and
  flags `grounded`, `burning`, `flying`, `swimming`, `facing_left`. Clients
  always receive their own spawned position. Other characters may be outside the
  view.
- `world.input[slot]` reads the member's sample or `nil` for no member or
  sample. Hosts see the current sealed sample including Lua replacements.
  Clients see confirmed fields only, without coordinates for hidden cursors.
- Assign `world.input[slot] = sample` for a current member. On hosts the last
  assignment replaces the entire upcoming sample, including human input. Repeat
  movement each tick. Input alone never spawns a character. Interactive clients
  can write only their own slot. The last held sample supplies the next send.
  Taps queue in order with numbering, retries and host validation. Missing
  controllers or a full queue (32 taps) raise errors.

### Player samples

Use a plain sample table for assignments, `window.press` and held
[`window.on_sample`][sample] results. Invalid assignments, including `nil`,
unknown fields and conflicting controls, leave the previous sample intact. See
[Courier](demos/courier/init.lua).

Omitted controls are false. Coordinates are signed 32-bit world cells,
restricted to the room in fixed-grid host sessions.

- `left`, `right`, `up`, `down` and `hide_cursor` are booleans. Opposite
  directions conflict. `x` and `y` set the pointer (default 0, 0). Integer
  `radius` is 1 through 255 (default 6).
- `op` defaults to `"idle"`. Hold `"fill"` with `material` set to any declared
  name except air. Hold `"heat"` to melt or ignite, `"cool"` to apply cooling or
  extinguish flames, and `"ignite"` to light fuel or create the catalog flame in
  air. Hold `"mix"` to shuffle occupied terrain cells in the brush disk once per
  host tick. Heat, timers and paint move with each cell. The brush skips
  unloaded terrain and cells covered by players or props. Other held operations
  are `"erase"`, `"paint"` and `"drag"`. Use `tap = true` for a single
  application. Idle and drag reject taps.
- Discrete operations require `tap = true` (the default for these operations).
  Use `"cut"` (radius 16), `"dig"` (underfoot), `"jump"`, `"toggle_flight"`,
  `"grab"`, `"toss"`, `"kick"`, `"spray"`, `"paint_end"`, `"custom"`,
  `"shoot_arrow"`, `"shoot_fire_arrow"` or `"place"`. Placement requires `prop`
  set to a bound ID. Set `background = true` only if the binding permits it.
  Radius does not select the prop. Supply `material` only for fills and `prop`
  only for placements. A `"custom"` tap carries no built-in action. Read
  `p.input.op` in the host script to handle it. It uses the same numbering,
  retries and recording as other taps. Clients keep predicting movement through
  the tap. Only the host runs its custom effect.

### Placing and removing characters

Lobby members start without characters. Disconnects remove them automatically.
During live host gameplay use integer top-left coordinates for a 6 × 10 body
inside signed 32-bit cells or the fixed room. Vacant slots raise errors.

- `world.place_player(slot, x, y)` creates or moves a character even on unloaded
  or obstructed terrain. Moving releases grips, resets velocity, grounding and
  swimming, and preserves facing, flight, burning and any oil coating.
  Characters can act immediately. Placement activates the area. Send a sample
  such as `world.input[slot] = {}` each tick to keep it active beyond two
  seconds.
- `world.remove_player(slot)` removes the character while keeping membership.
  Removing an absent character is harmless. Remove then place for a fresh start.
- `world.player_fits(x, y)` returns `nil` if any covered chunk is unavailable,
  `false` for solids, powders or foreground props, otherwise `true`. It includes
  sleeping props and reserves full bounds for generated foreground props
  awaiting installation. Players, background props, liquids and fire pass. Check
  `world.cell` for hazards.

After successful callbacks, the host applies removals and the last placement per
slot before grid selection and input. Removing a character cancels any earlier
placement for that slot. Reads still see previous positions. Request missing
chunks at the four corners and retry later.

## Messages and state

Use [messages] for events such as a vote, [public state] for the latest result
that late joiners need, and [script state][state] for private host data that
must survive a checkpoint.

### Client and host messages

Send discrete events with a NUL-free topic of 1–255 bytes. Each send copies one
[serializable value](#data-serialization) immediately. Explicit `nil` arrives as
`data.null`. Try `make run DEMO=messages` in two terminals or press **P** for a
[local request](demos/messages/init.lua).

- `net.send_host(topic, value)` queues a client request in live gameplay or
  editable `window.on_event`, `window.on_motion` and `window.on_sample`. The
  next confirmed view acknowledgment carries input requests first, then requests
  from that view's gameplay callbacks, even without `game.on_view`.
- An editable host with a host message handler can also call `net.send_host`
  from those three input callbacks. Local requests use slot zero. The host
  records and delivers them before remote requests at the next tick.
- In live host gameplay `net.send_client(slot, topic, value)` addresses a
  current remote member (1–4, including spectators).
  `net.broadcast(topic, value)` reaches all current remote members and succeeds
  with none.

#### Message handlers

Register `net.on_message[topic] = handler` once per topic during setup. Reading
the field anytime returns its function or `nil`. Duplicate, late or non-function
registrations (including `nil`) fail. Delivery decodes the value and calls the
registered function or the optional fallback. Missing handlers ignore messages.

- The host calls `handler(slot, value)` or
  `net.on_client_message(slot, topic, value)`.
- The client calls `handler(value)` or `net.on_host_message(topic, value)`.

The host handles requests at the next tick after receipt and replays recorded
requests. The connection supplies the sender slot. Validate payloads, topics and
permissions on the host. Replies arrive with the next delivered view before
`game.on_view`. Skipped views preserve events in order. Include a tick or
request ID to distinguish batches. Disconnects clear undelivered events and
unprocessed requests. Invalidate delayed replies on leave before slot reuse.

#### Message limits

Each event costs three bytes plus topic and binary payload. Network sends allow
8,192 bytes per destination per host tick or client view. With a one-byte topic
this leaves 8,188 encoded bytes or an 8,185-byte string. Broadcasts share each
recipient's budget and fail for all if any is full. Host-local requests use a
65,535-byte queue per tick (65,528-byte string with a one-byte topic). Stalls
can fill queues. A network backlog over 65,535 bytes in either direction
disconnects the client. Invalid sends and overflow raise errors without
disturbing earlier sends. An uncaught error discards the batch.

### Public state

`net.topic[name]` holds the latest public value under a 1–255 byte NUL-free
name. `net.topic.hp.A` reads field `A` of topic `hp`. `net.topic["hp.A"]`
addresses a separate topic. Replacing `net.topic` or iterating it with `pairs`
raises an error.

- Read during live gameplay, host map and damage handlers or local
  `window.on_event`, `window.on_motion`, `window.on_sample`,
  `window.on_characters`, `window.on_preview` and `window.on_draw`. Missing
  topics return `nil`. Local callbacks see committed host state or the latest
  confirmed client view.
- Write during live host gameplay or host map and damage handlers. Assigning a
  [serializable value](#data-serialization) copies it immediately. Assign `nil`
  to delete or `data.null` to store null. Writes during a pending decode,
  including from finalizers, raise errors.
- Each read decodes an independent copy. Assign the whole table back to publish
  edits. Group fields that change together. Separate frequently changing values
  by name, as in [player health](demos/default/damage.lua).

Here the host publishes a team color when it receives a request such as
`net.send_host("vote", "blue")`.

```lua
function game.on_world()
    net.on_message.vote = function(slot, color)
        if color ~= "blue" and color ~= "gold" then return end
        net.topic.team = {color = color, chosen_by = slot}
    end
end
```

Later host callbacks see pending writes immediately. The host commits all topics
together on successful ticks. Each client's first view includes all topics.
Later views apply changes and deletions before callbacks. Multiple writes can
collapse into one update. Topic changes never invoke message handlers.

The snapshot length must fit an unsigned 32-bit integer. Count five bytes per
topic plus name and encoded value. The encoded view, including world and
messages, must fit one reliable ENet packet or the viewer disconnects. Test the
full first view.

#### Topic readers

`net.topic_reader(name)` returns a function on either role. Create it once and
call it from [local callbacks](#local-callbacks). It takes no arguments and
returns `value, changed`. Missing values give `nil`. The flag is true on first
read and record changes, including deletion and possible refresh of identical
data on a full snapshot. Until refresh or garbage collection, the reader retains
the encoded record and reuses its decoded object. Treat it as read-only. Local
edits persist in that reader alone. See [chat](demos/chat/init.lua).

```lua
local read_team = net.topic_reader("team")
local label

function window.on_draw(f, ui)
    local team, changed = read_team()
    if changed then label = text.layout(team and team.color or "Vote now") end
    ui.label(16, 16, label, 0xffffff)
end
```

### Script state

Read and replace `game.state` in live host gameplay, map callbacks and damage
handlers. This private binary string starts empty. Assign `""` to clear it. It
must fit Lua and an unsigned 32-bit byte count. Later callbacks see pending
writes. State and [public topics](#public-state) commit together after all grids
finish a successful tick. Outside ticks, each successful generator callback
commits its writes. Uncaught errors discard pending changes.

In-memory checkpoints carry these bytes, public topics, membership, active
zones, zone and timer ID sequences and pending prop events. Live timers and
queued input requests prevent capture and restore. Restore resumes after startup
and drops the previous tick's outgoing events. Rebuild process-local globals,
handles and other Lua objects from saved data. [Grove](demos/grove/init.lua)
saves a tree ID and [Sonar](demos/sonar/init.lua) stores hidden coordinates with
`data.binary_encode`. Recordings check script state, messages and live timer
count every tick.

## Timers and scheduled work

Use [tick timers] to run callbacks at specific ticks. Use [low-priority work] to
spread recurring jobs over several ticks. Both require
[live host gameplay][play].

### Tick timers

Timer callbacks can schedule more timers. Delays and periods are integer ticks
from 1 through 2^53 − 1 at 60 Hz.

- `timer.after(delay, callback)` schedules once at the current tick plus
  `delay`. `timer.every(period, callback)` starts after one period and repeats
  at that interval. Both return a positive numeric session ID below 2^53 and
  invoke `callback(id, tick)` with a decimal tick string.
- Equal deadlines run in scheduling order. Repeats reschedule with the same ID
  just before their callback. `timer.cancel(id)` returns true on removal,
  including self-cancellation of repeats or cancelling a later callback due this
  tick. Unknown, completed and cancelled IDs return false.

Scheduling raises on deadline overflow, more than 65,535 live timers or more
than 2^37 − 1 IDs per session. Repeats end if the next deadline would overflow
64 bits. Pixelfall retains callbacks until completion, cancellation or shutdown.
Replay rebuilds timers from code. Live timers prevent checkpoint capture and
restore.

Here cancellation already holds the first slot at tick 30, so the last drop
falls on tick 25.

```lua
function game.on_world()
    function game.on_start()
        local rain = timer.every(5, function()
            world.spawn_material("water", 320, 450, 3)
        end)
        timer.after(30, function() timer.cancel(rain) end)
    end
end
```

### Low-priority work

`timer.work_slice(ready, limit [, round])` selects recurring jobs in live host
gameplay. Supply an array of integer IDs 0–63 and an integer limit 0 through
2^53 − 1. Each call returns a new ascending array of up to `limit` distinct
ready IDs, empty for zero limit or no jobs. `round` accepts
[seed values](#game-settings) and defaults to the current tick (zero in
`game.on_start`).

Selection wraps from zero-based rank `(round * limit) % count` in the sorted
distinct IDs. With `ready = {0, 1, 2}` and limit 2, ticks 1–3 give `{0, 2}`,
`{1, 2}` and `{0, 1}`. Fixed sets and limits give equal service over a cycle.
The script owns the array and runs selected jobs. Save pending IDs in
[script state](#script-state) for checkpoints.
[Reservoirs](demos/reservoirs/init.lua) measures one tank per tick.

## World queries and commands

During [live gameplay][play], both roles can inspect [terrain] and
[prop data](#prop-queries). On the host,
[request missing chunks](#requesting-chunks),
[keep zones active](#keeping-world-zones-active) or [queue edits][edits].

### Reading the loaded world

Both roles query signed 32-bit world cells during live gameplay. Hosts read the
last completed simulation across all grids and completed sleeping chunks.
Clients read the confirmed live area, excluding loading placeholders, stale
prefetch and predictions. Reads never load terrain or wake solvers.

#### Material names and bytes

Use the game's [catalog](#defining-materials) for all operations. Two local
conversions also work during setup.

- `world.material_name(byte)` returns the material name for a registered ID.
  Byte zero is `"air"`.
- `world.material_byte(name)` returns its ID. Unknown bytes and names raise
  errors. IDs follow declaration order and stay constant as a material ages. The
  host tracks elapsed time separately. A transformation changes the ID to the
  product's ID.

#### Cells and chunks

Host material queries separate terrain from props. Clients see the composite
plane including foreground props and visible airborne drops. Cell, chunk and
rectangle reads return `nil` if any required chunk is unavailable.

- `world.cell(x, y)` returns material name and raw byte.
- `world.chunks()` lists loaded chunk origins as `{x=..., y=...}` in cells.
  Order can change as grids move.
- `world.chunk(x, y)` returns `bytes, left, top` for the containing 64 × 64
  chunk. Index its row-major copy with
  `bytes:byte(1 + (y - top) * 64 + x - left)`.
- `world.cells(x, y, width, height)` copies a rectangle across chunks. Index the
  result with `bytes:byte(1 + dy * width + dx)`.
- `world.count_material(name, x, y, width, height)` counts without copying.
  Counts include units of every age. Zero means the whole area was available.
  Both rectangle calls require positive integer dimensions, an area of at most
  2,147,483,647 cells and a last cell in range.

#### Prop queries

On the host `world.props()` returns an array of pieces, including generated,
player-placed and frozen pieces. Each has world origin `x`, `y`, original
`width` and `height` in cells, `pixels`, `material`, `damage_group`, rotation
`sine` and `cosine`, `vx` and `vy` in meters per second, `omega` in radians per
second, `liquid`, remaining `volume`, `fuse` ticks and flags `awake`, `enabled`,
`frozen`, `anchored`, `background` and `temporary`. Scripted pieces have an
`instance` string. Pieces in a solver also have an opaque `ref` valid for that
tick's callbacks only.

Use `world.props{group=1}` to return only pieces with `damage_group = 1`,
including frozen pieces and fragments. The filter uses the same plain
`{group=N}` table as [damage handlers](#damage-events). Groups must be integers
from 1 through 255. Invalid filters and filtering on a client raise errors.

On clients `world.props()` returns only visible prop coverage, grouped by chunk.
Each entry contains the origin `x`, `y` and a 4,096-byte `mask` indexed like
`world.chunk`. Bits 0, 1 and 2 indicate foreground, background and pickable
pixels. Empty chunks are omitted. The stream carries no solver identities or
hidden body data.

### Requesting chunks

In live gameplay `world.chunk_request(x, y)` targets the chunk containing a
signed 32-bit world cell.

- Hosts return true for loaded, pending or newly queued chunks, false outside a
  fixed room. Only new requests count toward the
  [command limit](#host-world-commands). Signed worlds can load into sleeping
  storage. Terrain is readable there. Generated props wait for a grid covering
  their footprint.
- Clients return true only for chunks in the confirmed live view. Streaming
  follows the view automatically.

Check `world.chunk` later. A tick 1 request normally installs during tick 2 and
becomes readable in `game.on_tick` at tick 3. `--slow-chunks` delays loading by
180–240 ticks. The earliest due request loads a whole
[group](#scripted-landmarks). [Survey](demos/survey/init.lua) waits for four
chunks before sampling them with `world.cells`.

### Keeping world zones active

During live host gameplay, zones keep terrain running without players.

- `world.add_active_zone(x, y, width, height)` returns a positive integer ID
  below 2^53. Use integer top-left cells and positive integer dimensions within
  signed 32-bit coordinates or the fixed room.
- `world.remove_active_zone(id)` returns true on removal and false for unknown
  or removed IDs. Committed IDs never repeat within a session.

The host rounds out to whole 64 × 64 chunks without margins, requests missing
terrain and advances each loaded chunk once per tick even under overlaps. Check
`world.chunk` on later ticks before placement. Large or distant zones can need
extra grids. Liquids and moving props stop at grid boundaries. After removal
uncovered chunks may pause after two seconds and unneeded grids may sleep
immediately.

Zone edits apply next step outside the command limit. Callback failure discards
edits and issued IDs. Storage or ID exhaustion raises errors. Grid allocation
failure stops the session. Zones survive fixed-room checkpoints. Save needed IDs
in `game.state`.

### Host world commands

Live host callbacks share 256 commands per tick, applied in order before player
actions. Reads see committed world data throughout callbacks. Uncaught errors
discard queued commands. Overflow and expired references raise errors. Use
signed 32-bit world cells. Placement skips occupied, loading or sleeping
locations.

- `world.spawn_material(name, x, y [, radius])` fills empty terrain in a disk.
  Integer radius ranges from 0 (default, one cell) to 2,147,483,647. Use a
  registered [material name](#material-names-and-bytes). Air clears terrain
  while leaving prop masks intact.
- `world.cut(x, y, radius)` applies the terrain's `hit` product (default air)
  and cuts props on both layers, respecting cut resistance. Use an integer
  radius from 0 to 2,147,483,647. It requires no player or placement binding.
- [`world.cut_into_prop(x, y, width, height [, options])`](#cutting-terrain-into-props)
  detaches selected terrain as free foreground props.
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

[Salvage](demos/salvage/init.lua) applies force by current `ref` and removes
crates by instance ID.

#### Cutting terrain into props

Call `world.cut_into_prop(x, y, width, height [, options])` during live host
gameplay. It queues one command and returns no values. The rectangle starts at
the top left. Both dimensions must be positive integers. All coordinates and the
cell count must fit signed 32-bit integers.

Only loaded cells in the last completed tick's active tiles participate. Each
live simulation grid handles its own intersection. The command skips existing
prop coverage and leaves players clear of new bodies. It never requests chunks
or applies terrain hit products.

The cut clears one cell from the inside of the rim to give the pieces room to
move. A 13 × 13 square of solid terrain yields an 11 × 11 prop. The rim follows
mask holes, clipped edges and solids left in place, including diagonal contacts.
A selection only one or two cells wide clears the selected solids without
producing a prop. Air and loose matter inside the selection do not create extra
rims.

Each remaining four-connected region of one source solid becomes a loose prop.
Larger regions split automatically to fit 255 cells per axis and 2,048 cells per
bounding box. Pieces carry their wall art, paint and material patterns. Use
[`world.props()`](#prop-queries) on later ticks to find the pieces. They have no
script instance. The normal once-per-second cleanup removes enabled pieces of
three pixels or fewer. Highly fragmented masks can create many bodies even with
cracks disabled.

The optional plain table accepts these fields.

- `mask` is a string of exactly `width * height` bytes in row-major order. Zero
  skips a cell and any other byte selects it. Omit to select the rectangle.
- `filter` is a material name or a `"#tag"` selector. It restricts all effects,
  including deletion, to matching original materials. Omit for all materials.
- `shards` is an integer from 2 to 16. Each bounded region splits along
  procedural cracks into this many pieces, up to its pixel count. The seed, tick
  and region position determine the cracks. Narrow gaps remove some seam pixels
  while preserving connectivity. Omit to keep regions intact.
- `fallback` names a solid shell for materials marked `no_cut_prop`. The shell
  must allow cutting. These materials keep their original appearance. By default
  the cutter skips them and all non-solids.
- `delete="solids"` clears solids marked `no_cut_prop`. `delete="others"` clears
  non-solids, including powders, liquids and gases. `delete="all"` does both.
  Only `"others"` can accompany `fallback`.

Invalid arguments, unknown options, unknown names and selectors matching no
materials raise errors. Storage failure during execution stops the tick.

```lua
-- Cut a cross from rock, then break a tagged section into four pieces.
local arm = string.rep(string.char(0,1,1,1,1,1,0), 2)
world.cut_into_prop(80, 120, 7, 7, {
    mask = arm .. string.rep(string.char(1), 21) .. arm, filter = "rock",
})
world.cut_into_prop(100, 120, 32, 24, {filter = "#frozen", shards = 4})
```

See the [default cutters](demos/default/cut.lua) for circular masks.

## Damage events

Host scripts define hits and track health. Sources and handlers start empty. See
[player health and respawn](demos/default/damage.lua),
[archery scoring](demos/gallery/init.lua) and
[manual hits](demos/spillway/init.lua).

```lua
function game.on_world()
    world.damage_sources.props = {"impact", "arrow"}
    world.damage_handlers[{group=7}] = function(e)
        if e.kind == "arrow" then return false end
    end
    world.damage_handlers.props = "carve"
end
```

### Damage rules

Read and assign rules during host setup or live host gameplay. Player scopes run
from numeric slot 0–4 to `"players"`. Prop scopes run from nonzero `world.spawn`
instance string to plain `{group=N}` (`damage_group` 1–255) to `"props"`. Slot
rules survive reconnection. Instance rules follow the principal fragment. Clear
obsolete rules and rebuild dynamic rules from [script state](#script-state)
after restore.

- `world.damage_sources[scope]` takes one name or a plain array. The most
  specific list wins. `{}` disables built-in sources, `nil` restores
  inheritance. Reads return `nil` for inheritance or a fresh array in the order
  below without duplicates.
- `world.damage_handlers[scope]` takes a function, native handler or plain array
  of handlers. `{}` or `nil` clears it. Reads return `nil`, a single handler or
  a fresh array in execution order. Both rule types copy arrays and preserve
  previous rules on invalid assignments.
- Handlers run from specific to general on the same event table. Edits reach
  later functions. Return `false` to stop, `true` or `nil` to continue. Other
  results raise errors.
- Native prop handler `"carve"` requests the shell material's response for one
  occupied pixel after successful dispatch. The original `amount` must reach
  `hardness`. Weaker hits do not accumulate. A qualifying hit removes the pixel
  by default. The [shell material](#defining-materials) can instead move the
  pixel with `deform=true` or split the prop with `crack`. A `resistant` prop
  ignores all three effects. Edits to the event table do not affect the native
  request. Requests in one chain combine into one, even if a later handler
  returns `false`. A chain containing only `"carve"` runs in C and reads back as
  `"carve"`.

### Built-in sources

| Source     | Player                 | Prop                              |
| ---------- | ---------------------- | --------------------------------- |
| `"kick"`   | Kicked by a player     | Kicked on either layer            |
| `"fall"`   | Hard landing           | Unavailable                       |
| `"arrow"`  | Struck by an arrow     | Foreground hit                    |
| `"impact"` | Hit by a fast prop     | Hard collision                    |
| `"burn"`   | Per tick while burning | Per expiring fire pixel           |
| `"blast"`  | Unavailable            | Per pixel center in a bomb crater |

Landing on a prop can cause a player fall and prop impact without a second
player hit. An intact pixel returns to its shell material when the flame
expires. Movement, impulses, ignition, extinguishing, fuses, explosions, craters
and direct edits work independently of damage rules. Burning arrows can cause
both arrow and burn hits in a tick.

### Damage event fields

Built-in player hits have `amount=1`. For props, kicks and burns have strength
1, arrows 2 and blasts 4. A prop impact starts at 1 and gains a point for every
full 6 m/s of normal closing speed above 12 m/s, up to 255. These amounts reach
handlers even when the shell resists the hit.

Each event has `kind`, `amount`, `manual` (boolean), `tick` (decimal string),
and integer world cell `x`, `y`. Falls use the feet, player burns use the center
and prop impacts use the struck pixel. Arrow events also have a boolean
`burning`.

- `target` is `"player"` with `slot`, or `"prop"` with `piece`, `group` (zero if
  ungrouped) and optional `instance`. Piece numbers are local to the current
  solver. Use an instance string for persistent identity.
- `source_slot` identifies a kicker, shooter or player striking a prop.
  `source_piece` and optional `source_instance` identify a prop striking a
  player or an exploding shell. Unattributed contacts omit the source.

### Manual hits

In live host gameplay `world.damage(target, event)` queues a
[command](#host-world-commands) even with built-in sources disabled. Target a
numeric slot, decimal instance string or current piece `ref`. The plain event
table requires nonempty NUL-free `kind`. Optional fields are finite nonnegative
`amount` (default 1), `source` (slot or instance) and paired signed 32-bit world
cells `x`, `y`. For example,
`world.damage(0, {kind="cold", amount=2, source=1})` hits slot zero.

Hits default to player center or the occupied pixel nearest the prop's center of
mass. Cells outside the mask cannot carve. Missing targets, frozen props and
coordinates outside the target grid are skipped. Commands use rules after
callbacks, run before character removals and placements and can hit props
spawned earlier in the same pass.

### Damage handler access

Handlers run synchronously on the host, including replay. Use `game.state`,
`net.topic` and pure helpers. Defer live queries, timers, rule changes,
recursive hits and other commands to `game.on_tick`. Uncaught errors stop play
before publishing the tick.

Only in damage handlers, `world.particle(material, x, y, vx, vy)` emits one
airborne powder or liquid unit. Use signed 32-bit world cells and integer
velocities −128 to 127 cells per tick, Y down. Gravity adds one per tick while
vertical velocity is below 8. Returns true on success or false if the grid
cannot accept it, including unavailable cells or a full queue.

## Defining materials

Call `world.define_materials(spec)` once in shared `init.lua` before using
material names. Omit it for games that only need air. Both roles load the same
ordered arrays. The host and client compare catalogs on connection. C copies the
definitions and resolves names, including forward references, at setup. The
function returns no values. Invalid declarations raise an error and leave the
catalog unchanged. Editing the Lua tables later has no effect. See the
[default catalog](demos/default/materials.lua) for a complete game.

```lua
world.define_materials {
    tags = {"metal", "corrodible", "wet", "living"},
    materials = {
        {name="steel", type="solid", color=0x8fa1b8,
         tags={"metal", "corrodible"}},
        {name="water", type="liquid", color=0x118af0, map_color=0x0080ff,
         alpha=175, tags={"wet"}},
        {name="rust", type="powder", color=0xb04c28},
        {name="acid", type="liquid", density=110, color=0xa9ee40},
    },
    players = {{tags={"living"}}},
    reactions = {
        {source="#metal", target="water", self="rust", one_in=180},
        {source="acid", target="#corrodible", other="air", one_in=3},
    },
    contacts = {
        {source="#wet", player="living", effect="quench"},
        {source="acid", prop="corrodible", effect="erase"},
    },
}
```

Use plain tables and dense, nonempty arrays. Omit unused arrays. Only
`materials` is required. Names are case-sensitive strings of 1–47 bytes without
NUL or a leading `#`. Material names must be unique and cannot be `air` or
`random`. Declare up to **253 materials**. Each uses one ID, even when timed.
The first declaration gets ID 1. The last possible ID is 253. Air occupies ID
zero. The engine reserves 254 and 255 for collision queries. Brush IDs and prop
placement numbers are independent.

### Material fields

Each entry requires `name` and `type`. Choose `"solid"` for fixed terrain,
`"powder"` for falling grains, `"liquid"` for flowing pools or `"gas"` for
rising particles that can also drift sideways. A `"source"` emits flames above
itself. An `"explosive"` detonates during the next active blast pass. Both
require a catalog `flame`.

- `color` and `surface` are integer RGB values from 0 to 0xffffff. Color
  defaults to white. Surface defaults to a lighter tint below a different
  material. `alpha` ranges from 0 (transparent) to 255 (default, opaque).
  Visibility leaves solid collisions intact. Solids accept `pattern="plain"`
  (default), `"brick"` or `"plank"` independently of buoyancy.
- [PNG map layers][maps] use each material's display `color` as its RGB key by
  default. Set `map_color` to an integer from 0 to 0xffffff to use a different
  key, or `false` to leave the material out of matching. Omit `map_color` or set
  it to `true` to use the default. Integer keys take precedence over display
  colors, and duplicate integer keys raise an error. When materials share a
  default key, the first declared material wins. A match places bare material
  with its own color, opacity and surface.
- `density` is an integer from 1 to 255, default 150 for powders and 100
  otherwise. Heavier powders and liquids sink through lighter liquids. Liquids
  of equal density share pressure and diffuse into each other. Liquids with
  density at least 100 provide buoyancy. Set `float=true` on a solid for buoyant
  props. Set `random=false` on a liquid to exclude it from random reservoir
  contents. Powders can fall through the catalog flame.
- `burn` names the ignition product. An adjacent hot cell ignites the material
  with probability 1 in `one_in` per contact. Direct ignition always succeeds.
  When a powder burns into a different powder, the grain can shift one cell left
  or right into open space. `hot=true` radiates heat to the four cardinal
  neighbors. `quench=true` extinguishes adjacent flames and sources, converting
  the quenching cell to the catalog's `vapor`. Player effects use contacts
  below.
- On solids, `no_cut_prop=true` disables automatic use as a shell when
  [cutting terrain into props](#cutting-terrain-into-props). It defaults to
  false and leaves explicit `asset.prop` definitions available.
- On solids, `detach_min_pixels` enables [falling terrain](#falling-terrain).
  Omit it to keep the material fixed.
- On solids, `hardness` (integer 1–255, default 1) sets the minimum
  [damage amount](#damage-events) for `"carve"` on props. Set `deform=true`
  (boolean, default false) to dent the shell without losing pixels. A point hit
  can move one pixel up to four cells per axis inside the occupied bounding box.
  Blasts first dispatch all hits on a piece, then bend exposed sections away
  from the explosion by up to five cells. A section can move only if every pixel
  through its thickness qualified for carving. Thin sections bend more easily.
  Leave empty space in the mask for the metal to move into. The image and paint
  follow the bend. A packed shell stays unchanged. Containers can only move
  pixels into holes in their original shell. These settings leave terrain,
  direct edits and contact rules alone.
- On solids, set `crack` to an integer from 2 to 16 to aim for that many
  fragments on a qualifying hit. Omit it to disable cracking. Combining it with
  `deform=true` raises an error. For example, the default demo uses
  `hardness=2, crack=2` for rock and `crack=8` for ice. The first qualifying hit
  before mask repair starts a seeded crack. For a blast, the approved pixel
  nearest the explosion starts it. Further branches split the largest piece.
  Terrain and direct cuts are unaffected.
- `shard_material` optionally names a powder or liquid for cracked props. A
  fragment smaller than `shard_min_pixels` converts one unit per shell pixel.
  The minimum is an integer from 1 to 2048 and defaults to 4. Set it to 1 to
  keep every fragment. The crack can also shed pixels along seams where space
  allows. Debris settles in open cells and enters the particle queue when its
  cell is occupied. Conversion keeps pieces intact if their debris cannot be
  held locally. Without a shard material, cracking preserves the shell pixels
  and a hit on a single-pixel prop removes it. Using `shard_material` without
  `crack`, or `shard_min_pixels` without `shard_material`, raises an error.
- `hit` names the grid product of a cut or impact, e.g. glass to shards. `melt`
  is the product of heat, with priority over ignition. `cool` selects the
  cooling brush product. Omit a transformation to disable it. An ordinary cut
  removes the cell. Use `"air"` to clear a reaction input or expire a timer.
- `conduct=true` gives a solid or liquid a temperature. It excludes `hot=true`
  and `lifetime`. A conducting solid requires a liquid `melt` product. It starts
  cold and melts at 255. A conducting liquid requires a `cool` product that is a
  conducting solid melting into that liquid. Fresh liquid starts at 255, accepts
  heat up to 415 and solidifies below 160. Heat carries over in both directions
  between conducting phases.
- Each hot liquid adds four heat units per adjacent conductor per tick. Other
  hot materials add two. The heat brush adds 16. The cooling brush removes 16
  from conducting liquids and resets solid heat to zero. Conductors glow from
  32, ignite fuel from 96 and lose one unit per face exposed to air every eight
  ticks. Their own pair rules run only at zero heat. A hot source that changes
  itself to a conducting solid by a pair rule retains 192 heat.
- `heat_cost` (1–238, default 64) sets what a neighboring conductor spends to
  turn this material into its `melt` product. It must have at least 16 units
  left afterward. This applies to changes of material only. Adjacent conductors
  exchange heat directly. A conducting liquid can transform one neighbor per
  tick and can boil a `quench=true` neighbor only every eighth tick. Without
  boiling, a quenching neighbor draws one unit per tick from a conducting liquid
  and one every four ticks from a conducting solid.
- Pair `lifetime` (1–255 active grid ticks) with `expire` (product name) on
  powders, liquids or gases. Each new unit, including a reaction product, starts
  with a random age from zero through `floor(lifetime / 4)`. For example, a
  lifetime of 240 gives each pixel 180–240 active ticks before expiry. The timer
  travels with the unit and pauses while the tile sleeps or the unit is airborne
  as a particle.
- `stain` sets a [paint byte](#byte-arrays-and-indexed-textures) for liquid
  contact with solids and props. `edge` sets the surrounding spatter (defaults
  to `stain`). Increase `stain_one_in` for sparser marks.
- `tags` lists names declared in the catalog's `tags` array.

The optional top-level `prop` selects the default solid shell (otherwise the
first solid). Set `flame` to a hot gas with a lifetime of at least two ticks for
ignition in air and burning props. Set `vapor` to a gas released by quenching
(default air). All probability denominators are integers from 1 to 255 and
default to 1. Random choices use the simulation seed.

### Falling terrain

Set `detach_min_pixels` (integer 1–2048) on a solid to let unsupported pieces
fall. Combining it with `no_cut_prop=true` raises an error. For example, the
[default demo](demos/default/materials.lua) and [Depths](demos/depths/init.lua)
set `detach_min_pixels=4` on wood. A wooden bridge stays up while either end
touches rock. After both ends are cut, pieces with at least four pixels become
free foreground props and smaller scraps disappear immediately.

At the end of the tick, the host checks the neighbors of solids that were
removed or lost their ability to anchor other solids. Placing material in air or
loading a map alone never starts a check. Support travels up, down, left and
right through any detachable solids to fixed solid terrain. Props, players,
loose matter and diagonal contacts give no support.

A search stops at a grid edge or an inactive or unloaded tile and leaves the
structure in place. It takes another lost contact to start a new search.

Each detached material forms separate pieces under the usual
[prop size limits](#cutting-terrain-into-props). The minimum applies to each
piece after splitting. Pieces keep their edges, paint and material, and start
moving on the next active tick. Normal prop cleanup still applies.

### Tags and interactions

Declare up to 64 unique names in `tags`. Attach them independently to materials,
[props](#defining-a-prop) and characters. The optional `players` array assigns
one `{tags={...}}` table per slot in order, starting with slot zero. Omitted
slots copy the first entry. Omit `players` for untagged characters.

Two optional tag names affect friction. Declare them like any other tag. The
host applies them during simulation and clients use them to predict walking.

- `slippery` on a solid or powder reduces grip at its surface. A prop with this
  tag or a slippery shell slides on other surfaces and gives riders less grip. A
  character with this tag always coasts and takes longer to reverse direction on
  foot. Slippery characters keep their usual pushing force.

- A `slippery` liquid reduces friction at each prop contact point it touches.
  Touching it anywhere on the body coats a character for 180 active ticks (three
  seconds). Each contact refreshes the timer.

- A liquid tagged `wash` removes the coating only when the character touches no
  slippery liquid. Washing leaves permanent tags intact. The default catalog
  uses `slippery` for ice and oil and `wash` for water.

Use the following catalog fields for other interactions.

- `reactions` accepts up to 1,024 directed rules. Both `source` and `target`
  select a material by name or a nonempty group with `"#tag"`. Air cannot be
  selected. Each ordered pair may appear once. Give at least one product, `self`
  for the source and `other` for the target. Omitted products leave that input
  unchanged. Optional `one_in` sets the chance per adjacent pair. Each active
  source visits up, left, right and down after movement. Quenching takes
  priority, then successful rules, then heat. A changed source stops. Newly
  formed products wait until the next reaction pass to act as sources. Exposed
  [prop pixels](#defining-a-prop) participate as either input using the shell
  material and its material tags. Grid sources act first, then prop sources in
  piece order. A liquid or gas covering a background pixel takes priority at
  that cell.

- `contacts` accepts up to 64 rules. Use the same `source` syntax, optional
  `one_in` and exactly one target tag without `#`. With `player`, choose
  `effect="burn"` or `"quench"`. Quenching wins across simultaneous contacts.
  With `prop`, choose `"burn"` (requires a flame) or `"erase"` (respects
  resistance). The first matching rule for each contact gets the roll. The
  simulation applies effects directly. No Lua callback runs per pair.

## Map generation

The host generates terrain on the main thread. Clients receive it in views. Omit
the generator for empty terrain. For a fixed map use
`world.map_generator("grotto.png")` in `game.on_world`. The image starts at
world (0, 0). Pixels with alpha 128 or higher use an exact material color match
when available. Unmatched pixels in that alpha range place the first declared
solid painted with the nearest palette color. Pixels with alpha below 128 and
areas beyond the image stay empty.

### Layer order and replacement

`world.map_generator(source [, groups])` accepts a game-relative PNG path, live
[image handle](#managing-texture-lifetimes) or array of plain layer tables. Call
during host setup or [live host gameplay][play]. Each call replaces the plan. An
empty array generates air. The engine copies the plan immediately, retaining
images, prop definitions and callback references. Invalid fields, groups, files
or allocation failures leave the previous plan intact.

```lua
function game.on_world()
    world.map_generator {
        {kind="landscape", surface=530, amplitude=36, scale=100, ink="m"},
        {kind="caves", y=600, scale=42, threshold=105},
        {kind="dungeon", x=-384, y=768, width=768, height=384, passage=16},
        {kind="fill", x=96, y=480, width=192, height=32, material="air"},
    }
end
```

Generation starts empty and applies intersecting layers in order. Later writes
win. Replacement affects future generation, including pending requests.
Installed chunks, edits and sleeping terrain keep their contents. Checkpoints
save terrain and pending props. To restore a dynamic plan in another game
instance, save its parameters in [script state](#script-state) and reapply them
in the first gameplay callback. Update `game.rules_version` for logic or
captured data changes.

With the [sample catalog](#defining-materials), `factory.png` uses the declared
steel and water map colors. A layer's optional `colors` can add or override RGB
keys. Set `material="wood"` in a catalog with wood to use the unmatched pixels
as painted wood, as the default demo does for its houses.

```lua
world.map_generator {
    {kind="image", source="factory.png", material="air",
     colors={[0x0080fe]="acid"}},
    {kind="reservoir", x=128, y=320, lining="steel", material="water",
     sand=4, sediment="rust"},
}
```

### Layer fields

Each layer requires `kind`. Numeric fields are integers in cells unless noted.
Use signed 32-bit `x`, `y` and positive `width`, `height` with the last cell
also in range. Native writes clip to these bounds. An omitted axis spans the
world. A size alone starts at zero and an origin alone extends to the positive
limit. Images and reservoirs have their own defaults. Optional `station` selects
`--regions` stations only (`true`), ordinary worlds only (`false`) or both
(omitted).

Use [material names](#material-names-and-bytes) for `material`. Replacement
clears old paint. Fill, landscape, caves, dungeon and building layers accept a
single [paint byte](#byte-arrays-and-indexed-textures) `ink` for solids. The
default solid or powder is air when that type is absent. Reservoirs require the
specified types.

- `"fill"` writes a rectangle (default first solid).
- `"image"` needs `source`, a [PNG](#reading-and-processing-images) within
  private image limits or a live image handle. Nonnegative source offsets
  `src_x`, `src_y` and destination coordinates default to zero. Size defaults to
  the remaining image and must fit it. Each nonzero byte writes one cell of
  `material` (default first solid). Override by single paint byte with a plain
  `palette` table, e.g. `palette={g="wood", C="water", N="air"}`. Solids keep
  the paint. PNG paths match exact RGB keys against the material catalog's
  default or explicit map colors. The optional plain `colors` table takes
  precedence and maps exact integer RGB keys to bare materials, including air.
  Both exact matches take precedence over `palette` and `material`. Source alpha
  below 128 skips the pixel in all cases.
- `"landscape"` fills the first solid by default at and below a smooth height
  line. Set signed `surface` (512), `amplitude` (48, range 0–65,535) and
  horizontal noise spacing `scale` (128, range 4–65,535).
- `"caves"` writes air by default where smooth 2D noise falls below `threshold`
  (128, range 0–256). Set `scale` (48, range 4–65,535) and `fade` (0, range
  0–65,535). A positive fade increases the threshold linearly from zero at the
  nearest layer edge to full strength that many cells inward, even across
  chunks. Narrow regions may never reach full strength. Without fade, zero
  threshold writes nothing and 256 writes everywhere.
- `"dungeon"` builds vaults (default first solid) with open rooms, passages and
  shafts. Set room spacing `scale` (96, range 48–1,024) and `passage` width (14,
  range 4 through `floor(scale / 3)`).
- `"building"` places pitched-roof houses (default prop material) above signed
  baseline `surface` (512). Set plot width `scale` (96, range 48–1,024) and
  maximum `floors` (3, range 1–32). Floors are 26 cells high.
- `"reservoir"` cuts an arched clearing and basin at (0, 0) by default. Set
  `width` (128, range 16–65,535), `height` (64, range 24–65,535), solid `lining`
  (first solid) and optional lining `ink`. Fill starts at `floor(height / 3)`
  with a liquid or powder `material` (first liquid). `sand` sets the bottom
  depth in cells (0 through `floor(height / 2)`, default 0). Use `sediment` to
  choose that powder (first powder).
- `"scatter"` tries one live `prop` per 64 × 64 tile with percentage `chance`
  (100, range 0–100). The prop must fit 64 × 63 cells. Each attempt checks up to
  12 columns for air across the box, solid terrain below center and support
  under an occupied bottom pixel. Box and floor must fit both tile and layer.
  Unsuitable sites are skipped and installation rechecks conflicts. Place after
  supporting terrain. See [Depths](demos/depths/world.lua) and its
  [biome props](demos/depths/props.lua).
- `"lua"` calls [`generate`](#scripted-landmarks).

Landscape, caves, dungeon, building, reservoir and scatter accept `seed`
([`game.seed` format](#game-settings), default 0) and use
`rng.seed_word(map_seed, seed)`. Grids align to world zero except reservoirs,
which use their own bounds, and scatter, which samples by world tile origin.

### Scripted landmarks

A `"lua"` layer requires `generate`. Bounds select triggering chunks or groups.
The function can edit the **entire** matching chunk or group. Omit bounds to run
on every generation. See the [castle](demos/default/map/castle.lua).

```lua
local function hall(chunk, x, y, seed, width, height, group, map_seed, station)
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

#### Chunk groups

Set optional `groups` during setup only. Supply an array of disjoint plain
rectangles with tile-aligned cell `x`, `y` (default 0) and positive tile counts
`columns`, `rows` (default 1). Cell dimensions and coordinates must fit signed
32-bit integers. Requesting any member generates the whole group, including at
startup. Budget about 20 KiB per tile plus props and callback work.

Independent chunks run before groups. For the same due tick, older requests run
first. Ties follow simulation grid order, scanning rows from top left, then
requests outside grids. Groups follow declaration order. Matching Lua layers run
once each in layer order.

#### Generator arguments and access

`generate` receives the chunk, top-left world coordinates, decimal
`seed = rng.seed_xy(map_seed, x, y)`, dimensions in cells, one-based group
index, decimal map seed and station boolean. Independent chunks are 64 × 64 with
group 0. Starting terrain runs before `game.on_start`. Later generation runs
after gameplay callbacks and before simulation on the due tick. Use
`game.state`, `net.topic`, helpers and assets in either phase. Queries,
commands, timers and plan changes require live gameplay.

#### Chunk methods

Chunk methods use integer cell coordinates relative to the top left, starting at
zero. The handle expires when the callback returns, even on error.

- `chunk:fill(material, x, y, width, height)` replaces a nonempty rectangle
  inside the chunk and clears its paint.
- `chunk:material(x, y)` returns the material name at an in-bounds cell.
- `chunk:stamp(image, x, y)` copies nonzero paint from an image handle or shared
  texture name onto solids. The image may extend outside the chunk if it
  overlaps it.
- `chunk:paint(pixels, x, y, width, height)` applies indexed paint in row-major
  order. The nonempty rectangle must fit in the chunk. It skips zero bytes and
  non-solid cells.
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

## Local controls and drawing

Games start without key bindings, including Escape. Use
[local callbacks](#local-callbacks) on either role to handle input and draw the
UI. Keep UI state local. Send decisions through [samples][sample] or [messages]
for replay.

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

Events and [frames][frame] use logical pixels from the top left, Y down, one
pixel per world cell. During resize, events use the displayed crop.

- `width`, `height` cover the world viewport. [Margins][options] `top` and
  `bottom` bring canvas height to `top + height + bottom`. Pointer `x`, `y` may
  be fractional or outside, resetting to (−1, −1) on leave. `focused` indicates
  keyboard focus. `time_ms` counts milliseconds since SDL initialization.
- Events and connected frames give the first visible cell `left`, `world_top`
  and grid `origin_x`, `origin_y`, `grid_width`, `grid_height`.
  `world_x = left + math.floor(x)` and
  `world_y = world_top + math.floor(y) - top` are unclamped. `in_view` excludes
  margins but ignores overlays and edit permissions. Check `editable`
  separately.

`window.on_event(e)` receives events in order, including during replay. Return
`true` to exit or `false` or `nil` to continue. Other results raise errors. Each
event includes [input status][sample], flags `shift`, `ctrl`, `alt`, `gui`,
`caps_lock`, `num_lock` and a string `kind`. Fields specific to other kinds are
absent.

- `"refresh"` runs before the first poll, when slot, permission, pending count
  or flight changes between polls, and optionally after presentation.
- `"key_down"` and `"key_up"` give physical SDL scancode name `key` (such as
  `"Escape"`), numeric `code`, layout-dependent `symbol` and boolean `repeated`.
- With text input enabled, `"text"` commits UTF-8 `text`, possibly multiple
  characters. Handle editing keys like Backspace in `"key_down"`.
  `"text_editing"` replaces temporary `text`, including empty strings, with
  zero-based selection `start` and `length` in characters (−1 if unavailable).
  `"text_candidates"` replaces the `candidates` string array (empty to clear),
  with `selected` (one-based, 0 for none) and `horizontal` flag.
- `"clipboard"` and `"keymap"` report clipboard and keyboard layout changes.
- `"motion"` gives relative `dx`, `dy`. `"wheel"` gives scroll `dx`, `dy`
  (positive Y up). `"button_down"` and `"button_up"` give `button` (1 left, 2
  middle, 3 right) and `clicks`.
- `"resize"`, `"enter"`, `"leave"`, `"focus"` and `"blur"` report window,
  pointer and focus changes. Clear held keys and end drags on blur.
- `"shutdown"` lets you finish a stroke before a close or interrupt. System
  shutdown always exits. Normal exits allow up to 2.5 seconds for the host to
  process queued presses and messages. Another exit request skips the wait.

`window.on_motion(x, y, dx, dy)` intercepts all motion in order, receiving
logical position and deltas directly without an event table. Set it to `nil` to
restore `"motion"` events with modifiers and geometry.

### Window input

Live window access on either role covers `window.on_open`, `window.on_event`,
`window.on_motion`, `window.on_sample` when `s.window` is true,
`window.on_preview`, `window.on_draw` and the [console](#lua-console). Before
opening and in headless games the following fields read as `nil` and reject
writes. Failed SDL operations raise errors. Use `pcall` for optional features
like clipboard access.

- Toggle `window.text_input` as fields gain or lose focus.
  `window.text_area(x, y, width, height, cursor)` positions the IME using
  logical pixels, positive dimensions and a horizontal caret offset from 0
  through `width`. Inputs and converted window coordinates must fit signed
  32-bit integers. Resizing reapplies the area. `window.text_area()` clears it.
- `window.clear_composition()` requests cancellation. Clear temporary text when
  cancelling or switching focus.
- `window.clipboard` reads or replaces NUL-free UTF-8 clipboard text (empty when
  unavailable). Read-only `window.has_clipboard_text` reports nonempty text.
- Read-only `window.key_down[name]` and `window.mouse_down[button]` report
  polled state, false without corresponding focus. Use an SDL scancode name like
  `"Left Shift"` and integer buttons 1–32. Use events for press order.
- Write `window.capture_mouse` to request or release capture. Reads report
  actual capture, including automatic drag capture. `window.cursor_visible`
  shows or hides the system cursor. Both are booleans.
- `window.cursor` selects `"default"`, `"text"`, `"pointer"`, `"wait"`,
  `"crosshair"`, `"progress"`, `"move"`, `"not_allowed"` or a direction (`n`,
  `s`, `e`, `w`, `ne`, `nw`, `se`, `sw`, `ns`, `ew`, `nwse`, `nesw`) followed by
  `_resize`, such as `"ew_resize"`.

### Sampling player controls

Events and samples include local `slot` (−1 for a read-only host, 0 while
connecting), `editable`, `pending` (unconfirmed presses at entry) and `flying`
(last confirmed flight state). Check `editable` before submitting. Events stay
read-only until the first world frame. Sampling may start earlier.

- `window.on_sample(s)` runs once per local input opportunity including headless
  play, except during replay and built-in benchmarks. Return a held
  [player sample](#player-samples) without taps, `{}` for neutral controls, or
  `nil` for queued presses only. A client's gameplay assignment to
  `world.input[s.slot]` takes precedence for the next send.
- `s.step` is a positive local schedule index at `s.hz` (60 per second) and may
  skip on clients. `s.window` and `s.demo` indicate an open window and `--demo`.
  `s.left` is the world X of the character's reference 640-cell view independent
  of camera, zero before spawning.
- In editable `window.on_event`, `window.on_motion` or `window.on_sample`,
  `window.press(sample)` queues a tap. Omit `tap` or set it to `true`. The
  oldest press supplies the network operation and target until acknowledged. The
  client previews queued presses in order, one per sample, so a jump or flight
  toggle can appear while an earlier press awaits confirmation. Held controls
  supply movement on retries. When the only queued press is a grab, a client's
  held drag also supplies the current target. If the host picks something up at
  the original point, it uses the latest target on the following tick, even if
  that tick's sample is lost. Overriding the grab with a different operation or
  pickup point discards the target. If the host script later releases the grip
  or grabs another object, retries of the first press cannot move the new grip.
  The queue holds 32 presses and raises on overflow. For custom events use
  [`net.send_host(topic, value)`][messages].

### Camera

On either role, `local camera = window.camera` gives the persistent local target
at startup and during play. Unselected fields read as `nil`. Invalid writes fail
individually.

- `camera.follow = slot` tracks slot 0–4 even outside the view. Empty slots use
  the default until a character spawns, including after slot reuse.
- `camera.x, camera.y = x, y` selects a fixed center in signed 32-bit world
  cells. Either write preserves the other coordinate, initially zero.
- `camera.follow = nil` clears either target. The default follows your character
  or uses the starting view before spawn. Observers follow an available
  character.

The view stays within available grids. Clients keep the confirmed crop until the
next arrives. Moving the camera leaves input, generation and simulation activity
unchanged. Headless sessions have no display. Region stations keep their fixed
crop.

`window.on_characters(slot, spawned)` runs on the first world view and changes
to viewer slot (−1 for observers) or spawned characters, except at fixed
stations. `spawned[slot + 1]` covers all five slots as booleans, including
distant characters. Use `net.topic` to choose a target.

### Displayed frame

`window.on_preview(f, fx)` runs over world pixels before upload.
`window.on_draw(f, ui)` runs after world and players, before presentation. Both
share a fresh frame table, so preview can pass results to draw. The engine
reuses `fx` and `ui` across frames. Drawing may repeat or skip ticks
independently of `game.on_view`.

While `f.connecting` is true, only draw runs. It receives
[window geometry][events], focus, time, session label `mode` and `slot` (−1
while connecting or observing). Connected frames add world geometry and these
fields.

- `map_width`, `map_height` include minimap padding. `map_scale` is cells per
  map pixel. `spray_width`, `spray_height` describe the stencil.
- `tick` and `verified` are numeric displayed and latest confirmed ticks.
  Interactive hosts draw the latest verified tick. A client can draw one tick
  behind when updates arrive together. It draws the latest tick when an update
  delivers topics or messages, changes the character list, runs `game.on_view`
  or a lobby callback, or executes a console command. `waiting`, `demo` and
  `station` flag a waiting host, automatic controls and a fixed view.
- When the collision overlay is visible, `debug_right` and `debug_bottom` give
  the exclusive right and bottom edges of its readout in logical window
  coordinates. Use them to place other panels beside or below the readout.

#### Frame details

With `window.frame_details = true`, connected frames also include these fields.

- `players` is an array of five records indexed by slot + 1. Each has `slot`,
  RGB `color`, `flying`, `grounded`, `swimming` and `burning`. A visible
  character has displayed top-left `x`, `y` and confirmed world cell `world_x`,
  `world_y`. Optional `center_x` is the world X for position indicators.
  Optional `grip_x`, `grip_y` locate a grip on screen. Clients can preview a
  local pickup before confirmation. Local character movement and pulls can
  include up to 16 input samples. The local character and camera follow the
  client clock. Small position corrections ease out over subsequent samples.
  Passive prop motion and riding use up to eight ticks. These previews leave
  `tick`, `verified` and world queries unchanged.
- A player's optional `input` holds the displayed frame's confirmed sample.
  Visible targets use world coordinates. `pending` is an array of local
  prediction samples since the displayed tick. After a local grab, held drag
  targets appear even while the network retries an earlier press. Long stalls
  coalesce held samples to keep the latest controls. Targets keep their original
  world coordinates, even outside the current grid. The array is empty on the
  host.
- Region hosts supply `footprint` and `frozen`, the counts of region tiles and
  frozen pages, when a region footprint is present.

Use `hide_cursor = true` to keep targets out of shared views and
[targeted messages][messages] to share privately. The
[cursor test](tests/ui/init.lua) filters display by team.

#### Frame metrics

With `window.frame_metrics = true`, connected frames include these diagnostics.

- `rtt` is in milliseconds. `step_us` is the last host step's duration in
  microseconds, or zero on clients and when the step was unmeasured.
- `bytes_sec` is host transmission or client reception. The byte rate starts at
  zero until a full second has elapsed with metrics enabled. With hashing
  enabled, `digest` contains 16 hex digits.
- Hosts supply active tile and cell counts `active`, `active_cells`. Clients
  supply tile counts `live`, `cached` (extra prefetched tiles) and the count
  `unconfirmed` of samples awaiting confirmation.

### Drawing functions

Use `ui` only in `window.on_draw` and `fx` only in `window.on_preview`,
including saved functions. Both take logical window coordinates, signed 32-bit
integers for positions and nonnegative sizes, and RGB colors 0–`0xffffff` unless
specified. Rendering failures raise errors. See the
[sketchpad](demos/drawing/init.lua) and
[preview tools](demos/previews/init.lua).

- `ui.rect(x, y, width, height, color [, outline])` fills a rectangle or draws
  its border with `true`.
- `ui.line(x1, y1, x2, y2, color)` and `ui.point(x, y, color)` draw a line or
  pixel.
- `ui.ring(x, y, radius, color)` draws a one-pixel circular outline centered at
  `x, y`. Radius zero draws a point.
- `ui.cursor(radius, color, border [, square])` requests a native pointer for
  this frame. The pointer moves independently of redraws. Its hotspot is at the
  center of a ring of radius 0–32 logical pixels with a one-pixel outer border.
  Pass `true` for a square. The pointer ignores drawing clips. Set
  `window.cursor_visible` to the returned boolean and draw a fallback when
  false, for example if the window system cannot create the cursor. Omitting the
  call on a later frame restores the shape selected by `window.cursor`.
- `ui.grid(x, y, width, height, spacing, color)` draws dots starting at `x, y`
  every positive integer `spacing` pixels right and down. It excludes the right
  and bottom edges and preserves alignment under clipping.
- `ui.push_clip(x, y, width, height)` intersects the current clip with the
  rectangle. `ui.pop_clip()` restores it and raises on an empty stack. Frames
  start unclipped.
- `ui.text(x, y, text, color)` draws NUL-free text with SDL's 8 × 8 debug font.
  `ui.label(x, y, layout, color)` draws a [Unicode layout](#text-layouts). It
  rasterizes visible ink and reuses the same visible region across consecutive
  frames even if color changes. Shaping covers the full text.
- `ui.highlight(x, y, layout, first, last, color [, underline])` fills a
  `layout:selection` before drawing the label. Pass `true` after drawing for a
  one-pixel underline. Both use label coordinates and the current clip. Equal
  offsets draw nothing. Reversed ranges fail. Layouts cache the latest fill and
  underline separately.
- `ui.image(x, y, source [, w [, h [, opacity]]])` alpha-blends a
  [canvas](#editable-canvases), live image handle or resident texture name or ID
  within the clip. Positive dimensions default to source size and scale by
  nearest neighbor. Opacity is 0–255 (default 255). Missing images and upload
  failures raise errors. Check `texture.info` before drawing streamed art. Fully
  clipped and zero-opacity draws skip upload. Unchanged uploads persist across
  consecutive visible frames.
- `ui.minimap(x, y)` updates exploration and draws at that top left.
  `ui.minimap()` updates while hidden. Both require a world.

#### Placement and preview functions

On either role, `fx.cell(x, y)` reads one displayed world cell in logical window
coordinates during `window.on_preview`. It returns
`material, layer, image, airborne` from the current view before preview effects
and player drawing. Client reads include the displayed prop prediction.

- `material` is the catalog name, including `"air"`. Foreground props and
  airborne drops supply their own material. A background prop leaves the air or
  liquid in front of it in this field.
- `layer` is `"foreground"` or `"background"` for a visible prop, otherwise
  `nil`.
- `image` is the shared texture ID at that pixel, or `nil` for bare material,
  inline paint or private art. It may precede delivery to a client. Use
  [`texture.info`](#inspecting-images) to look up a resident image. Different
  props can share an image.
- `airborne` is true for a suspended drop.

The call returns `nil` outside the world viewport or grid and for unavailable
cells. Invalid coordinates and calls outside preview raise errors. The
[default cursor](demos/default/cursors.lua) combines this data with displayed
player positions to choose a local label.

Placement functions take a [placement ID](#placement-and-projectiles). Pass
boolean `background` where shown. True requires `allow_background`.

- `ui.size(id)` and `fx.size(id)` return placement width and height or no values
  for an unbound ID.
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
  slot 0 through 4 and returns whether the target can be grabbed. On a miss, it
  reports whether an available prop is within six world cells.

### Building buttons in Lua

The [HUD](demos/hud/init.lua) uses a reusable
[widgets module](demos/hud/widgets.lua). Create controls once. Assign
`window.on_motion = widgets.motion` and pass the same visible controls to
`widgets.event(controls, e)` and `widgets.draw(controls, f, ui)` for consistent
hit tests and Tab order. Buttons fire on release over the pressed control.
Sliders track drags beyond their bounds.

## Unicode text and fields

`text.valid_utf8(text)` works on both roles, even headlessly. It returns true
for well-formed UTF-8 without NUL, including empty strings, and rejects
non-strings. Check peer text before display. See [templates](#text-templates)
and [Unicode operations](#utf-8-library).

### Text layouts

`text.layout(text [, size [, width [, font [, spans]]]])` returns an immutable
layout. Creating and using layouts requires [live window access](#window-input).
Shaping and installed fonts depend on the machine. Reuse layouts until text,
style or wrapping changes. Lua collects unused handles.

- Supply literal NUL-free UTF-8 and a nonempty installed family name (default
  `"sans"`) or [game font](#game-fonts). Size defaults to 14 logical pixels or
  one pixel-font cell height.
- A width wraps at words, then graphemes. Omit or pass `nil` for explicit line
  breaks only. Use positive integer sizes and widths. Keep dimensions within
  2,097,151 pixels per axis for Pango.
- Optional `spans` is an array of tables with `style` set to `"bold"`,
  `"italic"`, `"underline"` or `"strike"`. Nonempty ranges can overlap. Styling
  precedes measurement and wrapping. See
  [chat formatting](demos/chat/format.lua).
- Spans and methods use zero-based byte offsets at UTF-8 code point boundaries.
  Ranges include `first` (default 0) and exclude `last` (default `#text`),
  selecting `text:sub(first + 1, last)`.

Layout geometry uses integer logical pixels relative to the top left. Hit
coordinates and label origins range from −2,097,152 to 2,097,151.

- `layout:size()` returns width and height.
- `layout:caret(offset)` returns strong caret X, Y and height.
- `layout:hit(x, y)` returns the nearest insertion offset and a boolean
  indicating whether the point was inside.
- `layout:move(offset, direction)` returns a byte offset bounded by the text.
  Use `"previous"` or `"next"` for grapheme boundaries, `"left"` or `"right"`
  for visual movement, `"word_start"` or `"word_end"` for the preceding word
  start or following end.
- `layout:selection(first, last)` returns rectangles with `x`, `y`, `width`,
  `height`. Pass offsets in ascending order. Equal offsets give an empty array.
  Wrapped or bidirectional selections can span multiple rectangles.
  [Draw](#drawing-functions) directly with `ui.highlight` and `ui.label`.

### Game fonts

Load fonts once in `window.on_open`. Both constructors require
[live window access](#window-input) and return handles for `text.layout`. Use
UTF-8 [game paths](#reading-and-processing-images). Ship files with every copy
and keep them available during play. Fonts never transfer over the network.
Unreadable or malformed files raise errors. Layouts retain needed resources
after Lua collects the font handle.

- `text.font(path [, ...])` creates a private family from TrueType or OpenType
  files. Supply matching faces together for bold and italic. Pango chooses the
  closest face and uses installed fonts for missing characters.
- `text.pixel_font(path, glyphs, cell_width, cell_height)` reads a PNG grid of
  whole, gapless cells. Use positive integer pixel sizes including any spacing.
  List distinct UTF-8 code points in row order, excluding controls. Supply at
  least one and leave unused cells at the end. Missing characters use `?` or a
  blank cell. Unmapped whitespace stays blank. Line breaks start rows.
- Pixel fonts use alpha as the mask, or brightness for an opaque PNG. `ui.label`
  tints it. Use integer multiples of cell height for nearest-neighbor
  enlargement. Underline and strike work. Bold and italic leave glyphs
  unchanged. Prefer scalable fonts for joining or combining marks.

The [chat header](demos/chat/init.lua) combines a
[symbol font](demos/chat/symbols.ttf) and a [pixel atlas](demos/chat/caps.png).

```lua
local heading
function window.on_open()
    local chars = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789?!.:"
    local caps = text.pixel_font("caps.png", chars, 6, 8)
    heading = text.layout("ROOM CHAT", 16, nil, caps)
end
```

### Editing fields

The [chat field](demos/chat/field.lua) implements a single-line editor with
focus, selection, undo and scrolling. Copy it into the game and call
`require("field").new(byte_limit, placeholder [, shape])`. Optional
`shape(text, size)` returns a layout preserving byte offsets for text and
placeholder.

1. Set `field:bounds(x, y, width, height)`. To give the field initial focus,
   call `field:focus(true)` in `window.on_open`.
1. Forward events to `field:event(e)`. It returns `"submit"` on Enter,
   `"truncated"` on overflow or `nil` otherwise. Only whole graphemes fit. If
   none fit, the selection survives.
1. Call `field:draw(f, ui, true)` in `window.on_draw`.

### Text templates

`text.template(text, values)` returns a string replacing `{name}` with a field
from the supplied table. It works locally on both roles, including startup and
headless play. Names match `[A-Za-z_][A-Za-z_0-9]*` case-sensitively. Double
braces escape literals. For example, `text.template("{{{name}}}", {name="Zoë"})`
returns `"{Zoë}"`.

The helper reads fields directly, ignores metatables and evaluates no
expressions. It copies strings literally, including braces and NUL, and uses Lua
string conversion for finite numbers and booleans. Malformed braces or names,
missing fields and other value types raise errors.

## Math and image helpers

Both roles can use these helpers throughout the session. Inputs stay unchanged.
Use finite numbers and pass seeds explicitly. Get the resolved seed in the
[world callback](#world-callback).

### Math

- `mathx.clamp(value, low, high)` returns the closest value in the inclusive
  interval. Require `low <= high`.
- `mathx.lerp(a, b, t)` returns linear interpolation from `a` to `b` for `t`
  from 0 to 1 inclusive.
- `mathx.trunc(value)` rounds toward zero.

### Random draws and child seeds

SplitMix64 seeds and zero-based draw indices accept the same numbers and decimal
strings as [`game.seed`](#game-settings). Results are independent of call order.
Divisors, bounds and grid steps are integers from 1 through 2^53 − 1.

- `rng.seed_word(seed, index)` returns the full 64-bit draw as a decimal string.
- `rng.seed_mod(seed, divisor [, shift])` returns the seed shifted right by 0–63
  bits (default 0), modulo `divisor`.
- `rng.seed_xy(seed, x, y)` returns a decimal draw for signed 32-bit integer
  coordinates, packing `y` into the high 32 index bits and `x` into the low 32.
- `rng.random(seed, index)` scales the high 53 bits to `[0, 1)`.
- `rng.random_int(seed, index, bound)` returns the full draw modulo `bound`.
- `rng.random_bytes(seed, index, count)` returns a string of the high byte of
  each successive draw, wrapping indices modulo 2^64. Integer `count` ranges
  from 0 through 2,147,483,647.
- `rng.random_grid(seed, x, y, width, height, choices [, bits [, step_x [, step_y]]])`
  returns a [byte grid](#byte-arrays-and-indexed-textures). For each pixel
  `px, py` starting at `x, y` in signed 32-bit coordinates, take the low `bits`
  (integer 1–64, default 64) of the `seed_xy` draw at
  `floor(px / step_x), floor(py / step_y)`. Steps default to 1. Pass `nil` for
  default bits with custom steps. Integer `choices` (1–256) gives the remainder
  modulo that number. A nonempty string selects a byte by zero-based remainder
  modulo length, so `"ggJ"` weights `g` twice as heavily as `J`.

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

Binary Lua strings preserve zero bytes. Bytes are integers 0–255.

- `data.bytes_count(data, byte)` counts occurrences in a string.
- `data.bytes_map(data, lookup)` returns an equal-length string replacing each
  byte `b` with `lookup:byte(b + 1)`. Supply exactly 256 lookup bytes.
- `data.bytes_pack(values)` returns a string from an array of bytes. All three
  accept empty data.
- `texture.color(byte)` returns numeric `0xRRGGBB`, or 0 for zero or unknown
  indices.
- `texture.is_paint(byte)` returns true for ordinary paint. Zero, reserved
  effects and unknown indices return false. Zero shows the underlying material.

Byte grids use exactly `width * height` bytes in row-major order. Dimensions are
positive integers whose product fits a signed 32-bit index and whose string fits
Lua. Transforms preserve arbitrary bytes, including masks and noise. See the
[Courier skyline](demos/courier/skyline.lua).

- `texture.resize(pixels, width, height, new_width, new_height)` returns
  nearest-neighbor bytes sampled at destination pixel centers.
- `texture.crop(pixels, width, height, x, y, crop_width, crop_height)` returns
  bytes for an in-bounds rectangle with zero-based integer top left.
- `texture.rows(rows [, transparent])` returns `pixels, width, height` from an
  array of equal-length nonempty byte strings. An optional one-byte marker
  becomes zero, as in `asset.image(texture.rows({"g.g", ".J."}, "."))`.

### Reading and processing images

Both roles can read PNG files and convert colors from startup. Use
[editable canvases][canvas] for local RGBA edits. For indexed pixels, the host
can register [shared textures][catalog] during setup or create
[image handles][images] during setup and play.

- `texture.read(path)` returns `pixels, width, height` as an
  [indexed byte grid](#byte-arrays-and-indexed-textures) without registering it.
  Use a regular PNG under the game directory. Absolute paths, NUL, empty
  components, `..` and symlinks fail. Invalid files and read failures raise
  errors. Budget four temporary RGBA bytes per pixel. Crop or resize before
  registration if needed.
- `texture.index(rgb [, alpha])` returns the numeric palette byte used by PNG
  decoding. Supply integer `0xRRGGBB` and alpha 0–255 (default 255). Alpha below
  128 gives zero. Otherwise squared RGB distance selects the nearest paint,
  breaking ties by lowest index. Pack indices with `string.char`.

## Editable canvases

Both roles can edit local straight-alpha RGBA canvases from startup, even
headlessly. Lua collects unused canvases. Budget four bytes per pixel plus
scratch space for filters, flood fill and conversions. Use `ui.image` for
display or export indexed bytes for world assets. See
[Afterglow](demos/afterglow/init.lua) and
[Magic Circles](demos/circles/seal.lua).

### Creating and exporting

Use integer dimensions 1–65,535 with at most 16,777,216 pixels. Bytes run row by
row from the top without padding. Colors are integer `0xRRGGBB`. Alpha and
opacity are integers 0–255 (default 255 with a supplied color).

- `canvas.new(w, h [, rgb [, alpha]])` creates a filled canvas, transparent
  black if color is omitted. `canvas.load(path)` loads a game-relative PNG
  preserving RGBA under [the usual path rules](#reading-and-processing-images).
- `canvas.rgba(bytes, w, h)` copies four bytes per pixel (red, green, blue,
  alpha) into a new canvas. `c:rgba()` returns a snapshot as `bytes, w, h`.
- `canvas.indexed(bytes, w, h)` copies one paint byte per pixel into a new
  canvas. Zero gives transparent black. Use `canvas.indexed(image:pixels())` or
  `canvas.indexed(texture.get(id))` for resident art.
- `c:indexed()` returns `bytes, w, h` mapped by `texture.index` (alpha below 128
  becomes zero). Hosts can use `asset.image(c:indexed())` or, during setup,
  `texture.add("badge", c:indexed())`.
- `c:size()` returns `w, h`. `c:get(x, y)` returns `rgb, alpha` in bounds.

### Drawing and text

Coordinates start at (0, 0) at the top left, increasing right and down. Use
integers from −16,777,215 to 16,777,215 unless specified. Shapes and fills
replace RGBA. Text blends over existing pixels. Use `blit` for translucent
layers.

- `c:clip(x, y, w, h)` intersects a new write rectangle with the canvas. Zero
  sizes give an empty clip. `c:clip()` resets it. Clips affect all edits,
  including effects. Reads, exports and constructors ignore them. Blur and
  outline can sample outside.
- `c:fill([rgb [, alpha]])` fills the clip or clears to transparent black.
  `c:flood(x, y, rgb [, alpha])` replaces the four-connected region of identical
  RGBA pixels at the seed inside the clip.
- `c:point(x, y, rgb [, alpha])` writes one pixel.
  `c:line(x1, y1, x2, y2, rgb [, alpha])` covers the same pixels in either
  direction, including endpoints.
- `c:rect(x, y, w, h, rgb [, alpha [, outline]])` and
  `c:circle(x, y, radius, rgb [, alpha [, outline]])` fill a rectangle or disk.
  Pass `true` for a one-pixel border. Circle radius is an integer 0–65,535.
- `c:arc(x, y, radius, start, sweep, rgb [, alpha [, segments]])` draws a
  one-pixel arc including endpoints. Angles are finite clockwise radians from
  positive X. Sweep up to one turn either way, zero for no arc. Segments default
  to automatic. Set 1–65,535 to join equally spaced points by lines.
- `c:diamond(x, y, rx, ry, angle, rgb [, alpha [, outline]])` fills a diamond or
  outlines it with `true`. Rotate horizontal and vertical radii clockwise in
  finite radians, round to nearest pixels and reflect across the center. Both
  arcs and diamonds center at `x, y` and accept fractional radii 0–65,535.
- `c:text(x, y, text, rgb [, alpha])` draws NUL-free UTF-8 with a built-in 5 × 7
  font in 6 × 8 cells. Printable ASCII uses uppercase shapes, newline starts a
  row and other characters become question marks.
- `c:label(x, y, layout, rgb [, alpha])` draws a [layout](#text-layouts) at its
  logical origin. Use `ui.label` coordinate limits. Like `text.layout`, this
  requires live window access.

### Cutting and composing

- `c:crop(x, y, w, h)` copies an in-bounds rectangle. `c:resize(w, h)` samples
  nearest neighbors at destination pixel centers. Both return independent
  canvases.
- `c:transform(mode)` returns a new canvas. Use `"flip_x"` for reversed columns,
  `"flip_y"` for reversed rows, `"cw"` or `"ccw"` for clockwise or
  counterclockwise quarter turns, `"half"` for 180 degrees.
- `dst:blit(src, x, y [, opacity [, mode [, sx, sy, w, h]]])` places a canvas at
  `x, y`. Supply all four trailing arguments for an in-bounds source rectangle.
  Self-copies read original pixels. The destination clip applies. Opacity scales
  source alpha before compositing.
  - `"over"` (default) composites source over destination with partial alpha.
  - `"copy"` replaces RGBA, including transparent pixels.
  - `"mask"` multiplies destination alpha by source alpha, `"erase"` by its
    inverse. Both preserve RGB and affect only the overlap.

### Generation and effects

- `c:gradient(first, last [, horizontal])` writes opaque RGB top to bottom or,
  with `true`, left to right. A one-pixel span uses the first color.
- `c:noise(seed, spacing [, octaves [, dx [, dy]]])` writes opaque grayscale
  value noise. Use a [seed](#random-draws-and-child-seeds), integer spacing
  1–65,535 and 1–16 octaves (default 1). Each additional octave halves weight
  and spacing, rounding spacing down and stopping before zero. Offsets default
  to zero. Offset pixels must fit signed 32-bit coordinates.
- `c:ramp(colors [, dither])` maps luma to 2–256 RGB colors ordered dark to
  light, preserving alpha. Pass `true` for 4 × 4 Bayer dithering.
  `c:luma_mask()` multiplies alpha by luma. Both weight RGB by 77, 150 and 29
  divided by 256.
- `c:hsv(degrees [, saturation [, value]])` rotates hue by −360 to 360 integer
  degrees and scales saturation and brightness by 0–16 (default 1). Channels
  clamp at full scale. Alpha stays unchanged.
- `c:outline(rgb [, alpha])` colors transparent pixels with a nontransparent
  neighbor above, below, left or right.
- `dst:blur(radius [, src])` applies a square box blur with integer radius
  0–127, weighting RGB by alpha and averaging in-bounds samples only. A separate
  same-size source stays unchanged and its clip is ignored. Omit `src` or pass
  `dst` to blur in place, using up to `radius + 1` extra rows beyond column
  sums. Radius zero copies RGBA exactly.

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

## Texture catalog

The [shared image catalog](#registering-and-removing-images) starts empty and
lasts for the Lua state's lifetime. Both roles can inspect it throughout play.
Clients receive shared images on demand. The default game
[loads static images](demos/default/assets/init.lua) in `game.on_role` and
generates [sky tiles](demos/default/assets/procedural.lua) and
[explosion frames](demos/default/assets/flash.lua) in `game.on_world`.

### Registering and removing images

Host setup only. The catalog holds 4,096 live images of up to 65,536 pixels
each, with dimensions 1–65,535. Use unique case-sensitive NUL-free names of 1–63
bytes. Registration assigns a presentation ID. Duplicate names and exhausted
capacity or IDs raise errors. During play use
[image handles](#managing-texture-lifetimes) for dynamic assets.

- `texture.add(name, pixels, width, height)` copies one paint byte or zero per
  pixel in row order and returns the ID.
- `texture.load(name, path)` loads a PNG under `texture.read` rules and returns
  the ID.
- `texture.remove(key)` removes an image and clears role bindings, returning
  true on removal or false if absent. Names become reusable. IDs stay retired.
  Removal fails while a live handle, published asset, prop definition, placement
  or generator retains the image.

### Inspecting images

On either role, `key` can be a name or integer ID (1–65,535). Lookups return
`nil` for missing images, including images still in transit. Invalid arguments
raise Lua errors.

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

## Assets and props

The host creates immutable images and prop definitions during setup and play.
See [Grove](demos/grove/init.lua) and the
[default game](demos/default/init.lua).

### Managing texture lifetimes

Images and props share reusable slots and unique, case-sensitive, nonempty
NUL-free names, separate from the [texture catalog](#texture-catalog). Omit the
name for an anonymous asset. A slot is reusable once its name and last handle
are gone. Definitions, queued commands, placements and map layers retain copies
or references. Releasing a handle leaves placed props intact.

- `asset.image(pixels, width, height [, name [, shared]])` returns a handle
  after copying one row-major byte per cell, zero or a
  [paint color](#byte-arrays-and-indexed-textures). Each dimension is 1–65,535.
  `asset.image_load(path [, name [, shared]])` returns a PNG handle using
  [`texture.read` rules](#reading-and-processing-images) and these dimensions.
- `image:pixels()` copies `pixels, width, height`.
- `asset.publish(name, handle)` assigns a free name to an anonymous live asset.
  `asset.unpublish(name)` frees the name for immediate reuse, returning true if
  it existed. Existing handles keep the old version.
- `asset.find_image(name)` and `asset.find_prop(name)` return a fresh handle or
  `nil` for absent or mismatched types.
- `image:release()` and `prop:release()` drop one handle. Repeated release is
  harmless. Other use after release raises errors. Lua collects unused handles.
  Release temporaries explicitly in loops as in [Quilt](demos/quilt/init.lua).

Images default to private. During setup `shared = true` also registers the image
in the catalog, requiring a name of at most 63 bytes and at most 65,536 pixels.
The catalog owns a separate reference. For moving props of at least 64 cells,
the engine can send private art once per viewer and reuse a versioned slot.
Smaller images and overflow travel as inline ink.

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
- `collide_while_anchored` — Boolean, default true. Set to false on a
  bottom-anchored background prop to let powder and other bodies pass through
  its rooted pieces. Those pieces still draw, take cuts and can burn. A fragment
  that loses its last root gains normal background collisions with terrain and
  powder.
- `material` — Any declared solid (default catalog `prop`). Paint and Spray
  affect visible surfaces. A flammable shell requires and uses the catalog flame
  for its burn timer. Conducting shells store heat per pixel, exchange it with
  neighboring conductors and glow over their paint. Heat and cooling tools apply
  the same material rules as on terrain. When a
  [reaction](#tags-and-interactions), `melt` or `cool` changes a pixel, the new
  material enters the grid at that position. Air leaves a hole and the catalog
  flame burns on the prop. Disconnected pieces split. The `hit` product applies
  to terrain only.
- `tags` — Array of declared [tags](#tags-and-interactions) for prop contacts
  and friction. Fragments keep these tags.
- `collider` — `"mask"` (default) or `"circle"` for a square bounding box. Mask
  colliders can smooth stepped slopes between cell centers. The original pixels
  determine placement, mass, cuts and liquid cavities.
- `roller_diameter` — Wheel diameter in cells, from 3 to 63. Zero (default)
  disables rollers. Requires a mask at most 64 cells wide and a diameter that
  fits both dimensions. For each round foot touching the bottom row, the physics
  solver fits a low-friction circle to approximate a free-turning wheel. The
  rest of the prop uses mask contacts. A foot that no longer fits after damage
  uses mask contacts too. Dragging within one roller radius of the grab point's
  height pulls through the center of mass. Use with `collider = "mask"`.
- `spin` — Boolean, default false. Apply a seeded initial angular velocity.
  Incompatible with a bottom anchor.
- `resistant` — Boolean controlling damage resistance. Defaults to true with a
  fuse and false otherwise. It blocks carving, denting, cracking and direct
  cuts.
- `damage_group` — Integer from 0 (default, ungrouped) to 255 for shared
  [damage rules](#damage-events). All fragments inherit the group.
- `liquid` — Any declared liquid or `"random"` for a seeded choice from eligible
  liquids. Supply exactly one of `volume` (1 to 65,535 cells) and `fill` (1 to
  255 cells per occupied mask pixel). The occupied pixel count after scaling
  times `fill` must fit in 65,535. By default the prop stores the liquid and
  leaks it after damage.
- `cavity` — Boolean, default false. With `liquid` and a fixed `volume`, place
  the liquid in the grid when the host spawns the prop. The scaled mask must
  enclose at least `volume` empty cells. Filling starts at the bottom and works
  left to right within each row. If any cell to be filled is occupied, the
  placement is skipped. Requires a foreground prop without initial spin or a
  background placement binding.
- `fuse` — Set 1 to 255 active ticks for an explosive. Incompatible with
  anchoring and liquids. `radius` controls the crater in cells (default 28,
  maximum 251). `reach` controls the shock wave (default 80, maximum 255, at
  least four beyond the crater). Zero selects the defaults.
- `cut` — Optional plain table for an explosive, for example
  `cut = {radius = 48, shards = 4, fallback = "rock"}`. On detonation the engine
  clears the crater, cuts the surviving terrain in a disk, then applies the
  shock wave to the new pieces and other bodies in the same tick. The required
  integer `cut.radius` in cells must exceed the crater radius and be at most the
  shock wave reach. Optional `shards` and `fallback` follow
  [the terrain cut rules](#cutting-terrain-into-props). Omit `cut` to skip
  terrain detachment.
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

Host setup only. Bindings retain images. Duplicate IDs, released or incompatible
props and late calls raise errors.

- `asset.bind_placement(id, prop [, allow_background])` binds a non-projectile
  and returns the supplied integer ID (64–254) for samples and previews. Set
  `allow_background` (default false) to true for a foreground prop usable on
  either layer. A private mask needs a free catalog entry named `preview-ID`.
  Masks over 65,536 pixels scale to prop dimensions. See the
  [demo tools](demos/default/tools.lua).
- `asset.bind_projectile(prop)` binds one positive-speed projectile to
  `"shoot_arrow"` or, with `burning = true`, `"shoot_fire_arrow"`. Unbound
  operations produce no shot.

## Data serialization

Both roles can encode and decode locally from startup. [Messages] and
[public topics](#public-state) use binary automatically with separate size
limits. Use explicit helpers for [private state](#script-state).

- `data.json_encode(value)` returns compact JSON. `data.json_decode(text)` reads
  one JSON value. Strings and object keys require valid UTF-8. Numbers decode to
  doubles. Keep large exact IDs and seeds as decimal strings.
- `data.binary_encode(value)` returns a binary string.
  `data.binary_decode(bytes)` reads one value. Strings and keys may contain
  arbitrary bytes. Integers from −2^32 through 2^32 − 1 use compact encoding.
  Other numbers, including negative zero, use 64-bit floats. Decoding requires
  shortest numbers and lengths and strictly increasing object keys in byte
  order.

Both accept booleans, finite numbers, strings, nulls and plain tables. `nil` and
`data.null` encode as null, which decodes to `data.null`. Consecutive keys from
1 encode as arrays. String keys encode as objects sorted by byte value. `{}` is
an object. `data.array()` creates an empty array. Created and decoded arrays
keep their shape when emptied and reject string keys on encoding. Repeated
references encode separately and decode as independent values.

```lua
local round = {scores = {3, 0}, winner = data.null, events = data.array()}
local json = data.json_encode(round)
-- {"events":[],"scores":[3,0],"winner":null}
local bytes = data.binary_encode(round)
assert(data.binary_decode(bytes).scores[1] == 3)
assert(data.json_decode(json).winner == data.null)
```

Cycles, custom metatables, sparse or mixed tables, unsupported values and
insufficient stack or memory raise errors. Decoders reject malformed input,
duplicate keys and trailing data.

## Bundled Lua libraries

Both roles load these before game code, including headless games and replays.
Each state caches its own modules. Bundled names take precedence over game
files. Use `utf8`, `lpeg`, `table.new` and `table.clear` directly or via
`require`. Load byte buffers with `local buffer = require("string.buffer")`.
Missing LuaJIT table or buffer modules stop startup and are logged.

### Patterns with LPeg

```lua
local name = lpeg.C(lpeg.R("az")^1)
local amount = lpeg.R("09")^1 / tonumber
local give = lpeg.P("/give ") * name * " " * amount * -lpeg.P(1)
local material, count = give:match("/give sand 12")
assert(material == "sand" and count == 12)
assert(give:match("/give sand 12x") == nil)
```

`lpeg.P` matches a literal or byte count, `lpeg.R` a byte range and `lpeg.C`
captures a string. Here `*` sequences patterns, `^1` repeats at least once,
`/ tonumber` converts digits and `-lpeg.P(1)` requires end of input.

`pattern:match(text [, start])` starts at a one-based byte position (default 1).
It returns captures, the position after a captureless match, or `nil` on
failure. Invalid patterns and capture errors raise errors. Prefer explicit
ranges for replay because `lpeg.locale()` depends on locale. See the
[LPeg 1.1 manual](https://www.inf.puc-rio.br/~roberto/lpeg/lpeg.html).

### Reusing tables and byte buffers

- `table.new(array, hash)` returns an empty table with capacity for nonnegative
  integer counts of array entries and other keys. `table.clear(t)` removes all
  entries in place while keeping storage. See the
  [flash generator](demos/default/assets/flash.lua) and
  [LuaJIT extensions](https://luajit.org/extensions.html).
- `buffer.new([size])` returns a growable buffer with initial capacity in bytes.
  `buf:put(...)` appends strings or numbers. `buf:get([n])` removes and returns
  up to `n` leading bytes (default all). `#buf` counts unread bytes.
  `buf:reset()` discards them while keeping storage. Both `put` and `reset`
  return the buffer. See the [castle generator](demos/default/map/castle.lua)
  and [buffer manual](https://luajit.org/ext_buffer.html).

### UTF-8 library

See
[luautf8 0.2.1](https://github.com/starwing/luautf8/blob/0.2.1/README.md#usage)
for full signatures and errors. `#s` counts bytes, `utf8.len(s)` counts code
points and `utf8.grapheme_indices(s)` yields inclusive one-based byte ranges for
graphemes. Convert each to [layout offsets](#text-layouts) with
`layout:selection(first - 1, last)`.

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

## Lua console

**F8** toggles the local console and stays hidden from game input. Each
submission runs as a separate chunk on the main thread in the game's VM. Globals
persist. Expressions display all results using [log formatting](#logging).
Errors appear in the console and preserve earlier changes. Type `world.` and
press **Tab** to list fields, including unset settings and callbacks, without
invoking getters.

Commands run before the next host tick's or confirmed client view's callbacks,
with that role's gameplay and local window access. Frozen settings, drawing
phases and edit permissions still apply. Commands run without live gameplay
while connecting or waiting, on region benchmark hosts and in recordings or
replays without gameplay scripts. Long commands block play. Console commands are
unrecorded, so simulation changes can break replay.

Opening sends `"blur"` and releases pointer capture. While open the console
consumes input, ignores capture requests, suspends `window.on_sample` and sends
neutral held controls. Keys and buttons read false. Drawing sees an unfocused
window and pointer (−1, −1). Resize and shutdown still work. Closing sends
`"focus"`, restores game text input and its area, and releases console layouts
and textures. Submitted commands still run.

### Print

`print(...)` writes a tab-separated console entry using `tostring`, even from
`init.lua` or while closed. No arguments give a blank line. Conversion errors
propagate. Log levels have no effect. Headless games keep standard output.

First use of `print` or F8 allocates storage for 256 output entries and 64
commands of up to 4,096 bytes each. Invalid UTF-8 and NUL in output become
replacement characters. Long output ends in an ellipsis. Oversized edits and
submissions beyond 16 pending commands report an error and preserve the draft.

### Logging

`game.log(level, value, ...)` writes one local engine log line on either role,
subject to the C log threshold. Supply `debug`, `info`, `warn` or `error`
(case-insensitive) and at least one value. The logger separates values with
spaces, escapes controls, quotes strings in tables and formats entries as
`[key] = value` in Lua iteration order. Cycles appear as `<cycle>` and
functions, threads, userdata and cdata as type names like `<function>`.
Formatting buffers the whole line and expands repeated references each time.
Stack exhaustion raises an error.

[asset]: #assets-and-props
[bindings]: #world-texture-bindings
[byte arrays]: #byte-arrays-and-indexed-textures
[callbacks]: #callback-execution
[camera]: #camera
[canvas]: #editable-canvases
[catalog]: #texture-catalog
[creation]: #creating-and-exporting
[damage]: #damage-events
[data]: #data-serialization
[edits]: #host-world-commands
[effects]: #generation-and-effects
[events]: #geometry-and-events
[fonts]: #game-fonts
[frame]: #displayed-frame
[game]: #settings
[images]: #managing-texture-lifetimes
[input]: #window-input
[layouts]: #text-layouts
[lobby]: #lobby-characters-and-controls
[low-priority work]: #low-priority-work
[maps]: #map-generation
[mathx]: #math
[menu]: #menus-and-admission
[messages]: #client-and-host-messages
[net]: #messages-and-state
[noise]: #noise
[options]: #window-settings
[pixels]: #byte-arrays-and-indexed-textures
[play]: #gameplay-callbacks
[players]: #player-state-and-input
[presentation]: #world-setup
[props]: #defining-a-prop
[public state]: #public-state
[rng]: #random-draws-and-child-seeds
[sample]: #sampling-player-controls
[serialization]: #data-serialization
[settings]: #settings
[shapes]: #drawing-and-text
[state]: #script-state
[templates]: #text-templates
[terrain]: #reading-the-loaded-world
[text]: #unicode-text-and-fields
[texture]: #texture-catalog
[tick timers]: #tick-timers
[timer]: #timers-and-scheduled-work
[ui]: #drawing-functions
[window]: #local-controls-and-drawing
[world]: #world-queries-and-commands

# Pixelfall Lua API

## Startup

Each process runs the game directory's `init.lua` once before starting a
session. This includes hosts, joining clients, solo games, replays and headless
runs. Joining clients read the game name and their local window settings.
Pixelfall keeps the LuaJIT state until the session ends. Callbacks share
globals, loaded modules and captured local variables with the startup script.

Only run games you trust. Scripts have access to the LuaJIT standard libraries.
In startup scripts and the role, world and window callbacks, relative paths in
`io.open` and `dofile` start in the game directory. `require("settings")` looks
for `settings.lua` and then `settings/init.lua` there. Pixelfall sets
`package.path` to `./?.lua;./?/init.lua` and clears `package.cpath`. Paths
passed to `--record` and `--replay` use the launch directory.

**Replay requires exactly the same Lua code used to record the session.** This
includes startup scripts, callbacks, the map generator and their modules. Keep
those files in place throughout play, replay and checkpoint restore. Pixelfall
checks the declared rules and simulation results. Matching the Lua source is the
game author's responsibility.

## Settings

The global `game` table provides settings and engine functions in `init.lua`,
its modules and callbacks. Assign settings as in the [demo](demo/init.lua).

```lua
game.name = "Pixelfall"
game.title = "Pixelfall demo"
game.seed = 57017
```

Pixelfall reads the final `game.name` and `game.seed` after `game.on_role`
returns. Assigning either field after startup raises a Lua error. Omit an
optional setting or assign `nil` to use its default.

- `game.name` identifies the game built on Pixelfall and is required. Supply a
  string of 1 to 255 bytes without a zero byte. The host disconnects joining
  clients whose game name differs. The comparison is case-sensitive.
- `game.title` sets the local window title. Supply a string of 1 to 255 bytes
  without a zero byte. Before the window opens, the last assignment sets its
  initial title. Once the window opens, each assignment updates it immediately.
  Assigning `nil` restores the game name and leaves `game.title` as `nil`.
  Invalid values and window update failures raise a Lua error at the assignment
  and leave the previous value intact. Headless processes store the setting
  without opening a window.
- `game.seed` sets the default seed for a new world. Supply a nonnegative
  integer below 2^53 or a decimal string from `"0"` through
  `"18446744073709551615"` for the full unsigned 64-bit range. The `--seed`
  option takes precedence. If both are absent, Pixelfall picks a random seed.
  Joining clients use the host's world and replays use the recorded seed.

To use a value returned by a module, assign it on `game`, for example
`game.seed = require("settings").seed`.

Assigning an unknown field on `game` or overwriting any engine function raises a
Lua error at the assignment. A missing `init.lua`, an uncaught Lua error, an
invalid setting value or a non-`nil` return from `init.lua` stops startup.
Pixelfall logs the error.

## Callback execution

| Callback                                    | Runs on                        |
| ------------------------------------------- | ------------------------------ |
| [`game.on_role(role)`](#role-callback)      | Host and client, even headless |
| [`game.on_world(seed)`](#world-callback)    | Host, even headless            |
| [`game.on_window()`](#window-callback)      | Host and client with a window  |
| [`game.on_start()`](#gameplay-callbacks)    | Host and client at start       |
| `game.on_player_join(slot)`                 | Host and client                |
| `game.on_player_leave(slot)`                | Host and client                |
| [`game.on_map_message`][map-events]         | Host after map completion      |
| [`game.on_main_message`][map-events]        | Map worker before generation   |
| [`game.on_client_message`][net-events]      | Host at the next tick          |
| [`game.on_host_message`][net-events]        | Client on confirmed views      |
| [`game.on_prop`](#gameplay-callbacks)       | Host after prop events         |
| [`game.on_tick(tick)`](#gameplay-callbacks) | Host before each tick          |
| [`game.on_view(tick)`](#gameplay-callbacks) | Client on confirmed views      |
| [`game.on_stop()`](#gameplay-callbacks)     | Host and client at shutdown    |

The startup callbacks run in the order shown. Solo games and replays use the
host role because they run the simulation locally.

## Role callback

Assign a function to `game.on_role` to finish local setup once Pixelfall knows
whether this process hosts or joins. For example, each process can label its own
window.

```lua
game.name = "Pixelfall"
function game.on_role(role)
    game.title = game.name .. " (" .. role .. ")"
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

Pixelfall calls the optional `game.on_window()` once after opening the local
window, before entering the main loop. Use it to configure that process's
window. A client can still be waiting for the host to accept the join.

For example, capture the role during startup and use it when the window opens.

```lua
game.name = "Pixelfall"
function game.on_role(role)
    function game.on_window()
        game.title = game.name .. " (" .. role .. ")"
    end
end
```

The callback takes no arguments. Pixelfall ignores return values. Omit it or
assign `nil` to skip it. Assigning a non-function value other than `nil` raises
a Lua error. An uncaught error in the callback is logged and stops the session.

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
iteration order. It expands tables up to eight levels deep, marks cycles with
`<cycle>` and uses `...` for deeper tables. Functions, threads, userdata and
LuaJIT cdata appear as type names such as `<function>`. Messages over 4,095
bytes end with `...` at a UTF-8 character boundary.

## Data serialization

These helpers run locally on the host, client and map worker, including during
startup. Use them with [messages](#client-and-host-messages), the
[public replica](#public-state) or [script state](#script-state). Each of those
APIs still applies its own byte limit.

- `game.json_encode(value)` returns compact JSON text. `game.json_decode(text)`
  reads one JSON value from a string. Strings and object keys must be valid
  UTF-8. Numbers decode to Lua doubles, so use decimal strings for large IDs and
  seeds that must stay exact.
- `game.cbor_encode(value)` returns a binary string. `game.cbor_decode(bytes)`
  reads one value in the same CBOR subset. All strings, including map keys, are
  CBOR byte strings and can contain arbitrary bytes. Containers have definite
  lengths. The encoder uses compact integers for whole numbers from −2^53
  through 2^53 and 64-bit floats otherwise, including negative zero. The decoder
  rejects integers outside that range, tags, text strings, shorter floats and
  indefinite lengths.

Both formats accept booleans, finite numbers, strings, nulls and tables. Use
`game.null` to keep a null field or array element. Encoding `nil` also writes
null. Decoding null always returns `game.null`.

Plain tables with consecutive integer keys from 1 encode as arrays. Tables with
only string keys encode as objects, with keys sorted by byte value for replay.
An empty table `{}` encodes as an object. Use `game.array()` to create an empty
array. Arrays created this way or returned by a decoder keep their array shape
when you remove the last element. Adding string keys to these arrays makes
encoding fail. Decoders return plain Lua tables and copy repeated references
independently.

```lua
local round = {scores = {3, 0}, winner = game.null, events = game.array()}
local text = game.json_encode(round)
-- {"events":[],"scores":[3,0],"winner":null}
local bytes = game.cbor_encode(round)
assert(game.cbor_decode(bytes).scores[1] == 3)
assert(game.json_decode(text).winner == game.null)
```

Each encoded string can be at most 1 MiB, with at most 64 nested tables. Invalid
arguments, unsupported values, cycles, custom metatables, sparse or mixed tables
and exceeded limits raise Lua errors. Decoders reject malformed input, duplicate
keys and trailing data. For messages from clients, use
`local ok, value = pcall(game.cbor_decode, bytes)` and check both `ok` and the
contents of `value` before acting.

## Math and image helpers

These functions run locally in scripts and callbacks. They have no shared state.
Pass seeds explicitly. Use [the world callback](#world-callback) when a draw
depends on the resolved seed.

Invalid argument types, nonfinite numbers and values outside the ranges below
raise Lua errors. Byte arrays are binary Lua strings, including any zero bytes.
Operations return new values and leave their inputs unchanged.

### Math

- `game.clamp(value, low, high)` returns the nearest number to `value` in the
  inclusive interval from `low` to `high`. The bounds must be in ascending order
  or equal.
- `game.lerp(a, b, t)` returns the linear interpolation between two numbers. The
  weight `t` ranges from 0 (return `a`) to 1 (return `b`).
- `game.trunc(value)` rounds toward zero. For example, `game.trunc(-2.7)`
  returns -2.

### Random draws and child seeds

The engine's SplitMix64 generator takes a seed and a zero-based draw index. Both
accept the same numbers and decimal strings as `game.seed`. Sampling the same
index always gives the same result, regardless of call order.

- `game.seed_word(seed, index)` returns the full 64-bit draw as a decimal
  string. Pass it to another helper or assign it to `game.seed` without losing
  precision.
- `game.seed_xy(seed, x, y)` returns a decimal seed for two signed 32-bit
  integer coordinates. The draw index packs `y` in the high 32 bits and `x` in
  the low 32 bits.
- `game.random(seed, index)` returns a number in `[0, 1)` using the high 53 bits
  of the draw.
- `game.random_int(seed, index, bound)` returns an integer from zero through
  `bound - 1` by taking the full draw modulo `bound`. The bound must be an
  integer from 1 through 2,147,483,647.
- `game.random_bytes(seed, index, count)` returns a string of `count` bytes for
  an integer count from 0 through 65,536. Each byte is the high byte of one
  draw, starting at `index` and advancing by one modulo 2^64.
- `game.random_grid(seed, x, y, width, height, choices [, bits [, step_x [, step_y]]])`
  returns a row-major byte string. For each pixel `(px, py)` starting at
  `(x, y)`, it uses the low `bits` of the `seed_xy` draw at
  `(floor(px / step_x), floor(py / step_y))`. The bit count is an integer from 1
  through 64 and defaults to 64. Each step is an integer from 1 through 65,535
  and defaults to 1. Larger steps repeat each draw over a block of pixels. Pass
  `nil` for `bits` to use all 64 bits with custom steps. Pass an integer
  `choices` from 1 through 256 to get the remainder modulo that number. Pass a
  nonempty string to use the remainder modulo its length as a zero-based offset
  into the string. For example, `"ggJ"` gives `g` twice the weight of `J`. All
  coordinates must fit signed 32-bit integers. The
  [image limits](#byte-arrays-and-indexed-textures) apply. Adjacent rectangles
  sample the same field.

### Noise

- `game.noise2d(seed, x, y)` returns smooth value noise in `[0, 1)`. Each
  coordinate can be fractional, from -2^31 through 2^31 - 1. At integer
  coordinates the value uses the high 53 bits of `game.seed_xy`, scaled like
  `game.random`. Between lattice points it interpolates along each axis with the
  cubic weight `t * t * (3 - 2 * t)`.
- `game.noise_grid(seed, x, y, width, height, spacing)` returns a row-major byte
  string with the image dimensions described below. All pixel coordinates must
  fit signed 32-bit integers. Spacing is an integer from 1 through 65,535 pixels
  per lattice step. For each pixel `(px, py)` starting at `(x, y)`, the byte is
  `floor(256 * game.noise2d(seed, px / spacing, py / spacing))`. Use the same
  seed and spacing for neighboring patches.

### Byte arrays and indexed textures

- `game.bytes_count(data, byte)` returns the number of occurrences of an integer
  byte from 0 through 255 in a string.
- `game.bytes_map(data, lookup)` returns a string of the same length as `data`.
  Each byte `b` becomes `lookup:byte(b + 1)`. Supply exactly 256 lookup bytes.
  Both `bytes_count` and `bytes_map` accept empty data.
- `game.bytes_pack(values)` returns a byte string from an array of up to 65,536
  integer bytes from 0 through 255. Use consecutive indices starting at 1. An
  empty array returns an empty string.
- `game.texture_color(byte)` returns the engine's numeric `0xRRGGBB` color for
  an integer palette index from 0 through 255, or 0 for an unknown or zero
  index.
- `game.texture_is_paint(byte)` returns true for an integer index from 0 through
  255 that can be used as ordinary paint. Zero, reserved effects and unknown
  indices return false. Zero is allowed in images to show the underlying
  material.

Images use one byte per pixel in row-major order. Each dimension must be an
integer from 1 through 65,535, with at most 65,536 pixels per image. The input
string must contain exactly `width * height` bytes. Both transforms preserve
arbitrary byte values, so they also work on masks and noise. They return pixel
strings only. Use [the catalog](#texture-catalog) to register a result.

- `game.texture_resize(pixels, width, height, new_width, new_height)` returns an
  image of the new dimensions using the engine's nearest-neighbor sampling at
  destination pixel centers.
- `game.texture_crop(pixels, width, height, x, y, crop_width, crop_height)`
  returns the specified rectangle. Its top left corner uses zero-based integer
  coordinates and the entire rectangle must fit inside the input.
- `game.texture_rows(rows [, transparent])` returns `pixels, width, height` from
  an array of equal-length, nonempty byte strings, one per row. Pass a
  single-byte string such as `"."` to replace that byte with transparent zero.
  With the marker omitted, each row is copied as given. For example,
  `game.image(game.texture_rows({"g.g", ".J."}, "."))` creates a 3 × 2 image.

For example, generate a patch of green and brown pixels and count the green ones
after scaling.

```lua
local seed = game.seed_word(57017, 4)
local field = game.noise_grid(seed, -16, 0, 32, 32, 8)
local lookup = string.rep("b", 128) .. string.rep("g", 128)
local pixels = game.bytes_map(field, lookup)
local scaled = game.texture_resize(pixels, 32, 32, 64, 64)
game.log("info", "Green pixels", game.bytes_count(scaled, string.byte("g")))
```

## Assets and props

The host can create immutable images and prop definitions throughout play. See
[the Grove game](demo/grove/init.lua) for a working example. The
[default demo](demo/init.lua) uses these same handles for shared PNG files,
generated images, placement tools and map exports.

### Managing texture lifetimes

- `game.image(pixels, width, height [, name [, shared]])` copies indexed bytes
  into a new image and returns a handle. Supply exactly one byte per cell in
  row-major order, either zero or a
  [paint color](#byte-arrays-and-indexed-textures). Each dimension is 1 to
  65,535 and the image holds up to 65,536 pixels.
- `game.image_load(path [, name [, shared]])` creates a handle from a PNG with
  the same path and decoding rules as `game.texture_read`.
- `game.publish(name, handle)` assigns a free name to a live anonymous image or
  prop. It returns nothing. Release the name with `game.unpublish` before
  assigning a new one.
- `image:pixels()` returns a copy as `pixels, width, height`.
- `game.find_image(name)` and `game.find_prop(name)` return a fresh handle or
  `nil` if the name is absent or refers to the other type.
- `game.unpublish(name)` drops the name and returns true if it existed. You can
  reuse the name immediately. Existing handles keep the old version.
- `image:release()` and `prop:release()` drop that handle. Repeated release is
  harmless. Using a released handle raises a Lua error. Lua also releases
  unreachable handles during garbage collection.

Images and prop definitions share 4,096 reusable slots and a namespace separate
from the shared texture catalog. Names are unique case-sensitive strings of 1 to
63 bytes without NUL. Omit a name for an anonymous asset. A name owns a
reference until unpublished. A slot becomes reusable when its name and last
handle are gone. Definitions, queued commands, tools and worker exports keep
their own copies or references. Releasing a handle leaves placed props intact.

Set the optional boolean `shared` to true to also register a named image in the
[presentation catalog](#texture-catalog) at startup. The catalog then owns a
reference for the session. A handle and its published name can be released
independently of that reference. Pass handles directly to props and world
bindings. The default is a private image. For moving props with at least 64
cells the engine can transmit private art once per viewer and reuse a versioned
slot. Smaller images and overflow travel as inline ink. Both forms permit
immediate handle reuse.

Release temporary handles explicitly in loops. A full pool triggers a garbage
collection before reporting an error. Invalid data, duplicate names, allocation
failure and attempts to manage assets on clients raise Lua errors.

### Defining a prop

`game.prop(options)` returns a handle to a new prop definition. Pass a plain
table with these optional fields. Unknown fields raise a Lua error.

- `name` — Publish for lookup with `game.find_prop`.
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
  fuse and false otherwise.
- `liquid` — `"water"`, `"blood"`, `"oil"` or `"random"` for a seeded choice.
  Supply exactly one of `volume` (1 to 65,535 cells) and `fill` (1 to 255 cells
  per occupied mask pixel). The bounding area times `fill` must fit in 65,535.
- `fuse` — Set 1 to 255 active ticks for an explosive. Incompatible with
  anchoring and liquids. `radius` controls the crater in cells (default 28,
  maximum 64). `reach` controls the shock wave (default 80, maximum 128, at
  least four beyond the crater). Zero selects the defaults.
- `speed` — Launch speed from 1 to 16 cells per tick for a 9 × 3 projectile.
  Supply an image and keep the right-center tip occupied. Set `attach` to stick
  on impact and `burning` to ignite targets. Both are booleans defaulting to
  false. In flight the sprite uses the same mask and sampling mode as the landed
  prop. Burning shots display light gray (`l`) as orange flame and emit sparks
  from those pixels. Projectiles exclude anchors, initial spin and liquid
  storage.

A prop can be up to 128 cells wide and 80 high with at most 2,048 cells in its
bounding box. Its scaled mask must occupy at least one cell, including a
bottom-row cell if anchored. See [the demo definitions](demo/props.lua).

### Placement tools and projectiles

Register tools on the host through the end of `game.on_world`. Invalid labels,
incompatible props, duplicate bindings and late calls raise Lua errors.

`game.bind_tool(label, prop [, options])` returns a placement key. Supply 1 to
12 printable ASCII bytes for the label. Pass a single prop for fixed placement
or an array of 1 to 16 prop handles for wheel sizes starting at 1. Larger brush
sizes select the last variant. Scrolling down from that size selects the next
smaller variant. Use plain arrays with consecutive keys starting at 1. A private
mask publishes a shared copy named `preview-KEY-VARIANT` for each variant.
Reserve catalog space and leave those names free.

Pass a slot number or a plain table of options as the third argument.

- `slot` — Key 64 to 95, default first available. Each key can be bound once.
- `position` — One-based toolbar position up to 255. Zero or omission appends.
  Ties follow key order. The first nine positions get number shortcuts.
- `alternate` — Another placement key to select while Shift is held. It must be
  bound by the end of setup.
- `background` — Set true to allow Ctrl to place a foreground tool on the
  background layer. Defaults to false.
- `color` — Toolbar RGB integer from 0 through 0xffffff. Defaults to 0x89df91.

`game.bind_projectile(prop)` binds one projectile with a positive speed to G or,
with `burning = true`, Shift+G. It returns nothing. Each action supports one
binding. An unbound action produces no shot. See
[the demo tools](demo/tools.lua).

### World setup

The host may call these functions through the end of `game.on_world`. They
return nothing and raise Lua errors for invalid arguments or late calls.

- `game.world_layout(centers, initial [, delayed])` sets player spawn centers
  and starting areas once. Use plain arrays with consecutive keys starting at 1.
  Pass one `{x, y}` pair in an array for all players or five pairs in slot
  order. Areas are `{x, y, width, height}` in cells, inside the 3,200 × 1,152
  starting grid. Each must contain every 6 × 10 player footprint. Loading covers
  whole intersecting chunks. `delayed` selects the starting area for
  `--slow-chunks` and defaults to `initial`. Omission of the call uses center
  (320, 576) and area (0, 0, 832, 896).
- `game.presentation(options)` accepts a plain table. `spray_width` and
  `spray_height` are odd integers from 1 to 33 (defaults 13 and 11).
  `parallax_x` and `parallax_y` divide camera motion by integers from 2 to 255
  (defaults 4 and 2). `flash_hold` is 1 to 8 ticks per frame (default 2).
  Omitted values retain the current settings.
- `game.rules_version(version)` sets a gameplay revision string of 1 to 63 bytes
  without NUL. Change it when changing callback behavior, map generation or the
  format of persistent script data. The recording and checkpoint rules include
  this revision, the callback set, world layout, tool physics, projectile
  definitions, generator module name, configuration, map groups and exported
  assets.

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
        local rain = game.every(5, function()
            game.spawn_material("water", 320, 450, 3)
        end)
        game.after(30, function()
            game.cancel(rain)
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
1. The host delivers [map messages](#map-worker-messages), then
   [client messages](#client-and-host-messages) in ascending sender slot order.
   The client delivers host messages. Each source preserves send order.
1. On the host, `game.on_prop(instance, event, fragments)` delivers the previous
   tick's scripted prop events in simulation order. The event is `"fractured"`
   or `"exploded"`. The count gives the number of surviving fragments. The
   principal fragment keeps the instance identifier.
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

### Client and host messages

Send named events from live gameplay callbacks, including start, membership,
messages and host timers. Each send copies a string `topic` of 1 to 63 bytes
without NUL and a string `bytes` of 0 to 4,096 arbitrary bytes. You choose the
encoding. Sends return nothing. Missing handlers ignore events, and handlers'
return values are ignored.

- A client calls `game.send_host(topic, bytes)`. The host receives
  `game.on_client_message(slot, topic, bytes)`.
- The host calls `game.send_client(slot, topic, bytes)` to reach one client, or
  `game.broadcast(topic, bytes)` to reach all current remote members. Each
  recipient receives `game.on_host_message(topic, bytes)`.

The connection supplies the sender slot. Validate the topic, payload and the
player's permissions on the host before acting. A target must be a current
remote lobby member (1 through 4), including spectators. Slot zero runs the host
script directly. Broadcasting to an empty lobby succeeds.

A client attaches requests to the acknowledgment for the current confirmed view.
The host handles them at the next tick after receipt. The client handles replies
with the next delivered view, before `game.on_view`, so local UI and controls
can react to confirmed host decisions. Skipping views preserves the order and
contents of queued events. Several host ticks can contribute to a single view.
Include a tick or request ID in your payload when you need one.

A successful send queues an event. Delivery requires the connection to stay open
and the receiver to keep advancing. Disconnecting clears unprocessed requests
and undelivered events for that connection. A reused slot can belong to another
player. For delayed replies, track the connection in your script and invalidate
pending requests on leave. Host callbacks run again on replay with the recorded
client requests.

Each destination allows 32 messages and 8,192 encoded bytes per host tick or
client view. Count three extra bytes per event plus its topic and payload.
Broadcasts share the targeted budget for each recipient. If any destination is
full, the broadcast fails for all. Several acknowledgments from one client can
arrive before the same host tick. In either direction, a backlog exceeding 256
events or 65,535 encoded bytes disconnects that client. Wrong roles, calls
outside live callbacks, invalid arguments and exceeding a send budget raise Lua
errors. An uncaught error stops the session and discards the batch.

### Public state

`game.replica()` returns the public binary string in live host and client
callbacks. It starts empty. On the host, `game.replica(bytes)` replaces it with
up to 4,096 bytes and returns nothing. Subsequent host callbacks see the pending
value immediately. A failed callback discards the pending write. Invalid values,
client writes and calls outside live callbacks raise errors.

Clients receive the latest value with the first view and on changes, before any
callbacks for that view. Multiple writes can collapse into one update. Use this
for shared state that late joiners need, such as the current round or a
scoreboard. Keep private data in [script state](#script-state).

For example, a client can request a team color and display the current color in
its window title. A late joiner sees the current choice even before making a
request.

```lua
game.name = "Team colors"

function game.on_role(role)
    if role == "host" then
        function game.on_client_message(slot, topic, color)
            if topic ~= "vote" then return end
            if color ~= "blue" and color ~= "gold" then return end
            game.replica(color)
            game.send_client(slot, "accepted", color)
        end
    else
        function game.on_start()
            game.send_host("vote", "blue")
        end
        function game.on_host_message(topic, value)
            if topic == "accepted" then game.log("info", "Accepted", value) end
        end
        function game.on_view()
            local color = game.replica()
            if color ~= "" then game.title = "Team " .. color end
        end
    end
end
```

### Map worker messages

The host and its [map generator](#map-generation) have separate Lua states. Use
the same topic and binary string rules as client and host messages. Each
direction allows 32 events and 8,192 encoded bytes per host tick or worker
batch, including all generated chunks in that batch.

- In a host gameplay callback, `game.send_map(topic, bytes)` queues a message
  for the persistent generator. It works even when no tiles are requested. A
  missing generator or worker raises an error.
- In the worker, assign `game.on_main_message(topic, bytes)` by the time the
  module's factory returns. The worker captures this optional function once. An
  invalid callback type fails startup. It runs before generation for the
  associated batch.
- In that handler or a chunk callback, the worker can call
  `game.send_main(topic, bytes)`. The host receives
  `game.on_map_message(topic, bytes)` in completion order. Messages from
  generating the starting terrain arrive on the first tick. Regenerating loaded
  terrain during checkpoint restore suppresses those events.

Sends return nothing. Invalid arguments, calls outside the specified callbacks
and exceeding a send budget raise Lua errors. Unhandled events are ignored.
Uncaught worker errors fail the batch and stop the session. The session also
stops if the host submits a 65th message batch while 64 are still outstanding.
Shutdown discards outstanding work.

A send at host tick N travels with map batch N+1. The host handles replies on
the first tick after accepting that batch, at the earliest N+2. Live worlds can
lag, and replay follows the recorded completion ticks. Keep generation
reproducible from configuration and coordinates. A restored worker starts with a
fresh Lua state.

For example, register `game.map_generator("terrain")` on the host. Send
`game.send_map("sample", "32")` from `game.on_start` and read the answer in
`game.on_map_message`. In `terrain.lua` the worker can use its map seed without
sharing a Lua table with the host.

```lua
return function(config, map_seed)
    function game.on_main_message(topic, bytes)
        if topic == "sample" then
            local x = tonumber(bytes)
            if x then game.send_main("sampled", game.seed_xy(map_seed, x, 0)) end
        end
    end
    return function(chunk, x, y)
        if x == 0 and y == 0 then game.send_main("origin", "") end
    end
end
```

### Tick timers

Schedule timers from host gameplay callbacks, including other timers. Clients
can skip ticks and use `on_view` for local updates. All delays and periods are
integer tick counts from 1 through 2,147,483,647.

- `game.after(delay, callback)` returns a numeric timer ID. The function runs
  once at the scheduling tick plus `delay`.
- `game.every(period, callback)` returns a numeric timer ID. The first call
  happens after one period, then repeats at that interval.
- Both call `callback(id, tick)` with the ID and a decimal tick string. Equal
  deadlines run in scheduling order. Repeats are rescheduled just before their
  callback. In the example above the cancellation was scheduled first for tick
  30, so the last drop falls on tick 25.
- `game.cancel(id)` returns true when it removes a timer. A repeating callback
  can cancel itself. Cancellation also works on a later callback due this tick.
  Completed one-shots, already cancelled and unknown IDs return false.

Use positive, exact integer IDs below 2^53 only within the current session. Bad
arguments, deadline overflow, allocation failure or exceeding 65,535 live timers
raise errors. A session can allocate at most 2^37 − 1 timer IDs. Repeating a
timer keeps its ID. A repeat ends if its next deadline would overflow the 64-bit
clock. The engine retains callbacks until completion, cancellation or shutdown.
Replays rebuild timers by executing the same code. In-memory checkpoints cannot
capture Lua closures. Capture and restore fail while timers are live.

### Lobby, characters and controls

The following functions run in live callbacks on either role. Slots are integers
from 0 (host, including a headless host) to 4. Arrays start at 1. Returned
tables are copies. Invalid arguments, calls outside live callbacks and attempts
to control unavailable slots raise errors.

- `game.lobby()` returns a table with `role` (`"host"` or `"client"`), local
  `slot`, member `count`, `capacity`, `tick`, `hz`, `chunk_size` and the
  host-only resolved `seed` as a decimal string.
- `game.players()` returns all members in slot order, including spectators.
  `game.player(slot)` returns one member or `nil` for a vacant slot. Every
  member has `slot`. A spawned character known to this process also has top-left
  world coordinates `x`, `y` in cells, `vx`, `vy` in cells per tick, cumulative
  `damage` and booleans `grounded`, `burning`, `flying`, `swimming`,
  `facing_left`. Positive Y points down. Missing position means the character is
  absent or outside the client's view.
- A member's optional `input` table has the fields accepted by `game.input`.
  Host reads see the current sealed sample including any Lua replacements.
  Client reads see only the confirmed sample fields sent for this view. A hidden
  cursor omits coordinates on clients.
- `game.input(slot, sample)` returns nothing. On the host this replaces the
  member's entire sample for the upcoming step. The last call wins, including
  over human actions. Send movement each tick to sustain it. An empty sample
  activates the character at rest. On an interactive client only the local slot
  is allowed. The last held sample supplies the next send. Each tap enters the
  numbered action queue in call order, with retries and host validation. An
  unavailable controller or a full queue (32 unconfirmed taps) raises a Lua
  error.

Supply a plain table. Omitted controls are false. Coordinates are signed 32-bit
world cells, restricted to the room in fixed-grid host sessions.

- `left`, `right`, `up`, `down` and `hide_cursor` are booleans. Opposite
  directions conflict. `x` and `y` set the pointer (default 0, 0). Integer
  `radius` is 1 through 16 (default 6).
- `tool` defaults to `"idle"`. Held tools are `"sand"`, `"water"`, `"rock"`,
  `"wood"`, `"ignite"`, `"oil"`, `"erase"`, `"blood"`, `"paint"` and `"drag"`.
  Set `tap = true` for a numbered press on any brush except drag. Idle and drag
  reject taps.
- One-shot tools require `tap = true` (the default for these tools). Use
  `"cut"`, `"dig"`, `"jump"`, `"toggle_flight"`, `"grab"`, `"toss"`, `"kick"`,
  `"spray"`, `"paint_end"`, `"return_to_spawn"`, `"shoot_arrow"`,
  `"shoot_fire_arrow"` or a bound placement key (64 through 95). Use
  `background = true` only with a placement that supports that layer.

```lua
function game.on_tick(tick)
    local p = game.player(0)
    if tick == "1" then
        game.input(0, {tool = "toggle_flight"})
    elseif p and p.flying then
        game.input(0, {right = true, up = true})
    end
end
```

### Reading the loaded world

These queries run on demand during live callbacks. Hosts read the last completed
simulation state across all grids and completed chunks in sleeping storage.
Clients read the current confirmed live area, excluding loading placeholders,
the stale prefetch ring and local predictions. Queries never request terrain or
wake a solver. World cell coordinates must be signed 32-bit integers. Invalid
inputs and calls outside live callbacks raise errors.

- `game.chunks()` returns an array of loaded chunk origins as `{x=..., y=...}`
  in world cells. Use the coordinates as keys if retaining a list. Order can
  change as the grids move.
- `game.chunk(x, y)` returns `bytes, left, top` for the chunk containing that
  cell or `nil` if unavailable. The copied binary string has 64 × 64 material
  bytes in row-major order. Read one with
  `bytes:byte(1 + (y - top) * 64 + x - left)`. The host sees terrain with props
  separate. The client sees the composite material plane, including foreground
  props and visible airborne drops.
- `game.cell(x, y)` returns the material name and raw byte, or `nil` if
  unavailable. `game.material_name(byte)` decodes a raw byte locally, even
  during setup. Values 0 through 8 mean air, rock, wood, sand, water, blood,
  oil, fuse and ember. Values 9 through 38 are smoke and 39 through 98 are fire,
  including their remaining lifetimes. Other values raise errors.
- On the host `game.props()` returns an array of pieces, including generated,
  player-placed and frozen pieces. Each has world origin `x`, `y`, original
  `width` and `height` in cells, `pixels`, `material`, rotation `sine` and
  `cosine`, `vx` and `vy` in meters per second, `omega` in radians per second,
  `liquid`, remaining `volume`, `fuse` ticks and flags `awake`, `enabled`,
  `frozen`, `anchored`, `background` and `temporary`. Scripted pieces have an
  `instance` string. Pieces in a solver also have an opaque `ref` valid for that
  tick's callbacks only.
- On clients `game.props()` returns only visible prop coverage, grouped by
  chunk. Each entry contains the origin `x`, `y` and a 4,096-byte `mask` indexed
  like `game.chunk`. Bits 0, 1 and 2 indicate foreground, background and
  pickable pixels. Empty chunks are omitted. The stream carries no solver
  identities or hidden body data.

### Requesting chunks

`game.chunk_request(x, y)` takes signed 32-bit world cell coordinates during a
live gameplay callback. It targets the 64 × 64 chunk containing that cell.
Invalid coordinates and calls outside live callbacks raise Lua errors.

On the host it returns true for an available or pending chunk, or queues a
request for the map worker and returns true. Requests use the normal load
schedule. Only a new request counts toward the host world command limit.
Repeating a request for the same chunk costs no extra commands. A bounded room
returns false for coordinates outside the room. In a signed world a chunk can
finish in sleeping storage. Its terrain can be read there, and generated props
wait for a grid to own their footprint. Use `game.chunk(x, y)` in a later
callback to check availability.

On clients it returns true if the chunk is available in the confirmed live view
and false otherwise. The network protocol streams chunks around the player's
view and has no explicit chunk request.

### Host world commands

Live host callbacks share a limit of 256 world commands per tick. The host
applies them in order before player actions. Reads see committed world data
throughout the callback pass. An uncaught error discards queued commands. Wrong
roles, invalid arguments, expired references and queue overflow raise errors.
Coordinates use signed 32-bit world cells. Placement targets loaded cells in the
current simulation grids. It skips occupied locations, loading tiles and chunks
in sleeping storage.

- `game.spawn_material(name, x, y [, radius])` fills empty terrain in a disk.
  Integer radius ranges from 0 (default, one cell) to 16. Use a lowercase
  [material name](#reading-the-loaded-world). Air clears terrain while leaving
  prop masks intact. Use the player erase tool to cut props too.
- `game.spawn(prop, x, y [, image])` queues a placement. An optional image
  handle or shared texture name replaces the skin. It returns a decimal instance
  string even if placement is blocked.
- `game.apply_force(target, fx, fy)` applies a center force for one tick as an
  impulse of force divided by 60. Components are finite numbers in newtons from
  -1,000,000 through 1,000,000. Pass an instance or a current piece's `ref`.
  Missing, disabled, frozen or anchored targets are skipped.
- `game.destroy(instance)` removes the principal piece, even in sleeping
  storage. Missing instances are harmless.

Only `game.spawn` returns a value among these commands.

### Script state

In host gameplay callbacks, `game.state()` returns the current binary string,
initially empty. `game.state(bytes)` replaces it with up to 65,536 bytes and
returns nothing. Subsequent callbacks in the same tick can read the pending
value. Invalid data, excess length and calls outside gameplay callbacks raise
errors. An uncaught callback error discards the pending value with the commands.

Use this string for state that must survive a bounded in-memory session
checkpoint. For example, [Grove](demo/grove/init.lua) stores the instance ID of
a temporary tree. Checkpoints carry these bytes, the public replica, lobby
membership, the timer ID sequence and pending prop events. Restore resumes after
startup. It discards the previous tick's outgoing events. Live timers, queued
client requests and pending map messages prevent checkpoint capture and restore.
Recreate private Lua objects from your own data as needed. The VM, arbitrary
globals and Lua handles have process-local lifetimes. Recordings check the state
bytes, replica, messages, lobby membership, timer ID sequence, live timer count
and pending events on every tick.

## Map generation

Register `game.map_generator(module [, options])` once on the host, through the
end of `game.on_world`. The generator supplies the starting area and future
chunks. Omitting registration gives an empty world. Clients receive the host's
views and never run a generator.

`module` is an ordinary Lua module name relative to the game root. Use nonempty
dot-separated components without slashes or NUL. For example, `"map.terrain"`
resolves to `map/terrain.lua` or `map/terrain/init.lua`, in that order. The
worker loads regular Lua source files through the game root. Use files and
directories without symbolic links.

`options` is a plain table with three optional fields, each defaulting to an
empty table.

- `config` holds the values the host prepares once. Use booleans, finite numbers
  or strings as keys and values. Strings can contain arbitrary bytes. Values can
  also be nested plain tables, up to 64 levels including the root. Registration
  copies the data and preserves repeated references within it. Each worker
  starts with its own copy. Later edits stay local to that Lua state. Cycles,
  metatables, functions and handles raise errors.
- `assets` maps up to 128 names to live image or prop handles or shared texture
  names. A name is a unique string of 1 to 63 bytes without NUL. Registration
  retains the selected versions, even if the game releases its handles or reuses
  the names.
- `groups` is an array of up to 64 disjoint rectangles. Each entry gives `x` and
  `y` in world cells, both multiples of 64, and positive `columns` and `rows` in
  tiles. Each group covers at most 1,024 tiles and must fit within signed 32-bit
  cell coordinates. Requesting a member generates the whole group in one call.
  The first member due completes every pending member. Existing edits survive
  duplicate arrivals.

Registration returns no values. Wrong roles, repeated or late registration,
malformed module names, unknown options and invalid field values raise Lua
errors.

```lua
function game.on_world(seed)
    local config = { moss_seed = game.seed_word(seed, 10), colors = "ggJ" }
    local pixels = game.random_grid(config.moss_seed, 0, 0, 4, 1, config.colors)
    local moss = game.image(pixels, 4, 1)
    local slab = game.prop { image = moss, width = 8, height = 3 }
    game.map_generator("terrain", {
        config = config,
        assets = { moss = moss, slab = slab },
        groups = {{ x = -128, y = 640, columns = 2, rows = 1 }},
    })
    moss:release()
    slab:release()
end
```

Each worker calls `require("terrain")` in its own Lua state. The module returns
a function that the worker calls once at startup with the configuration table,
the decimal map seed and a boolean that is true for the station benchmark. This
function returns the callback for each chunk or group. For example,
`terrain.lua` can reuse the host's moss seed and palette.

```lua
return function(config, map_seed, station)
    local moss = config.moss_seed
    return function(chunk, x, y, seed, width, height, group)
        if group == 1 then
            chunk:fill("rock", 0, 52, width, 12)
            chunk:stamp("moss", 62, 52)
            local sample = game.seed_xy(moss, x, y)
            local ink = game.random_grid(sample, 0, 0, 8, 3, config.colors)
            chunk:image("variant", ink, 8, 3)
            chunk:spawn("slab", 64, 50, "variant")
        end
    end
end
```

The host and worker can both require the same modules. Each state runs and
caches modules independently. Load dependencies at the top of the module to keep
file reads out of chunk generation. Missing modules, invalid return types or
uncaught errors during setup abort worker startup. See the
[demo generator](demo/map/terrain.lua) and [Grove](demo/grove/terrain.lua).

The worker provides basic Lua, string, table, math and bit operations,
[data serialization](#data-serialization) and the
[math and image helpers](#math-and-image-helpers). The worker also provides
`game.seed_mod(seed, divisor [, shift])` for exact integer draws. It returns the
remainder after shifting an unsigned seed right by 0 to 63 bits and dividing by
a positive signed 32-bit integer. The shift defaults to zero. Invalid arguments
raise a Lua error.

Direct file access, host globals, asset registration and `math.random` are
unavailable on the worker. Use trusted, deterministic code. A chunk may be
requested again or in a different order during replay or checkpoint restore.
Avoid shared counters and iteration orders that depend on table layout.

The callback receives empty terrain, its signed top-left world cell coordinates,
`game.seed_xy(map_seed, x, y)`, width and height in cells and the group's
one-based index. Independent tiles have size 64 × 64 and group zero. The
callback's return values are ignored. Methods take integer cell coordinates
relative to the top left, starting at zero. The chunk and up to 64 additional
local assets expire when the call returns. Local names follow the export rules
and cannot shadow exports.

- `chunk:fill(material, x, y, width, height)` replaces a nonempty rectangle
  inside the chunk and clears its paint. Use `"air"`, `"rock"`, `"wood"`,
  `"sand"`, `"water"`, `"blood"`, `"oil"`, `"ember"`, `"smoke"` or `"fire"`.
- `chunk:material(x, y)` returns the material name of an in-bounds cell.
- `chunk:image(name, pixels, width, height)` creates a local indexed image with
  the same limits as `game.image`.
- `chunk:pixels(name)` returns a copy of an image as `pixels, width, height`.
- `chunk:stamp(image, x, y)` copies nonzero paint from the named image onto rock
  and wood. The image may extend outside the chunk if it overlaps it.
- `chunk:paint(pixels, x, y, width, height)` applies indexed paint bytes
  directly in row-major order. The rectangle must be nonempty and fit inside the
  chunk. Zero bytes and cells other than rock and wood are skipped.
- `chunk:prop { name = "block", image = "brick", ... }` accepts the same
  [definition fields](#defining-a-prop) as `game.prop`. A local name is
  required. Use exported or local image names for the skin and mask.
- `chunk:spawn(prop, x, y [, image [, sample [, scope]]])` queues a named prop
  with an optional replacement image name. Its pivot must lie inside the chunk.
  The optional unsigned sample controls randomized contents. By default it uses
  the pivot tile's seed and the zero-based placement index in that tile. Leave
  `scope` unset to place the prop in all playable worlds or use `"endless"` to
  restrict placement to signed streaming worlds. Each tile can queue 256
  placements. The host attempts them in order once each footprint is loaded.
  Live edits and earlier occupied placements win.

Only `material` and `pixels` return values among the chunk methods. Bad
arguments, expired chunks and exhausted limits raise Lua errors. An uncaught
generator error or an output batch exceeding 128 MiB stops startup or play.
Generated walls and detached props retain the necessary paint and masks after
local images expire.

## Texture catalog

The catalog starts empty and lives as long as the Lua state. You can use the
texture functions in `init.lua`, modules, callbacks and later handlers. Register
static images in `game.on_role` as soon as the role is `"host"`. Solo games,
headless servers and replays also take this branch. Joining clients receive
images on demand from the host. They can inspect their local cache while
transfers are in progress.

The demo [loads fixed images](demo/assets/init.lua) in `game.on_role` and
[generates grain and sky tiles](demo/assets/procedural.lua) and
[explosion frames](demo/assets/flash.lua) in `game.on_world`. This example also
creates a variant from a file.

```lua
game.name = "Paint"

function game.on_role(role)
    if role ~= "host" then return end

    game.texture_load("spray", "assets/spray.png")
    game.bind_texture("spray", "spray")

    local pixels, w, h = game.texture_read("assets/spray.png")
    local small = game.texture_resize(pixels, w, h, 6, 5)
    local id = game.texture_add("small", small, 6, 5)

    game.log("info", "Small stamp", game.texture_info(id))
end

function game.on_world(seed)
    local moss = game.seed_word(seed, 10)
    local pixels = game.random_grid(moss, 0, 0, 16, 16, "ggJ")
    game.texture_add("moss", pixels, 16, 16)
end
```

### Reading and processing images

These functions work locally on either role. They use the same
[indexed pixel strings](#byte-arrays-and-indexed-textures) as
`game.texture_resize`, `game.texture_crop` and `game.bytes_map`.

- `game.texture_read(path)` returns `pixels, width, height` without changing the
  catalog. Pass a nonempty relative path to a regular PNG file inside the game
  directory, for example `"assets/fir.png"`. Absolute paths, NUL bytes, empty
  components, `..` and symbolic links are rejected. Invalid paths, read
  failures, invalid PNG files and oversized images raise Lua errors.
- `game.texture_index(rgb [, alpha])` maps an integer `0xRRGGBB` and optional
  integer alpha from 0 to 255 (default 255) to one palette byte as a number. PNG
  decoding uses the same rule. Alpha below 128 maps to transparent zero.
  Otherwise the nearest paint color wins by squared RGB distance, with ties
  going to the lowest palette index. Use `string.char` to pack indices into a
  pixel string.

### Registering and removing images

The host registers shared images during startup through the end of
`game.on_world`. The catalog holds 4,096 live images with the same pixel and
name limits as [dynamic assets](#managing-texture-lifetimes). Registration
returns an automatically assigned presentation ID. Use the name for lookup and
binding. IDs have no gameplay meaning.

- `game.texture_add(name, pixels, width, height)` copies indexed pixels.
- `game.texture_load(name, path)` loads a PNG directly from native memory using
  the same rules as `game.texture_read`.
- `game.texture_remove(key)` removes a startup image by name or ID and clears
  its role bindings. It returns false if absent and true on removal. A name can
  be reused. A retired ID stays reserved for this session. Removal fails if a
  live image handle, published asset, prop definition, tool or generator retains
  the image.

Invalid arguments, duplicate names, exhausted capacity, loading or allocation
failures, late changes and changes on clients raise Lua errors. The shared
catalog freezes before the worker starts. For repeated creation and removal
during play use [image handles](#managing-texture-lifetimes).

### Inspecting images

On either role, `key` can be a name or ID. Lookups return `nil` for missing
images, including images still in transit. Invalid arguments raise Lua errors.

- `game.texture_find(name)` returns the live ID.
- `game.texture_info(key)` returns `id, name, width, height`.
- `game.texture_get(key)` returns a copy as `pixels, width, height`. The string
  remains valid after removal.
- `game.texture_count()` returns the number of live images.
- `game.texture_at(position)` returns the same fields as `game.texture_info` for
  a one-based integer position from 1 to 2,147,483,647. Positions past the live
  count return `nil`. Removal moves the last entry into the gap.

### Network delivery

The host automatically sends images referenced by streamed tiles. Viewers
request missing preview, robe and sky images. The following helpers allow
explicit prefetch. Invalid arguments or use on the wrong role raise Lua errors.

- `game.texture_push(key [, slot])` asks the host to send a live image by ID or
  name to a connected remote slot (1 to 4). Zero or omission targets all current
  viewers. Returns true when accepted, including an empty broadcast. Returns
  false for a missing image, a disconnected target or an unavailable transport,
  including during startup before networking begins.
- `game.texture_request(id)` lets a client queue a numeric ID even before
  joining. It returns false for a retired ID or a view-local ID (0xf000 through
  0xf07f) and true otherwise. Duplicate requests coalesce. Use
  `game.texture_info` to check arrival.

### World texture bindings

`game.bind_texture(role, key [, index])` assigns a shared image by handle, name
or ID during host startup. Use a role string below. Supply a one-based index for
sky tiles and flash frames. The function returns nothing. Unknown roles, missing
images and invalid sizes or indices raise a Lua error. See the
[demo bindings](demo/assets/init.lua).

| Role      | Use           | Sampling                              |
| --------- | ------------- | ------------------------------------- |
| `"spray"` | Spray stencil | Scales to the configured stencil size |
| `"sky"`   | Sky           | Requires 240 × 240 per tile           |
| `"robe"`  | Player robe   | Scales to 11 × 12, facing right       |
| `"flash"` | Explosion     | Requires 97 × 97 per frame            |

Sky tiles 1 through 18 fill six columns by three rows, left to right from the
top. Scaling samples the nearest source pixel at each destination cell center.
Zero leaves the underlying material or gradient visible. An absent stencil
leaves surfaces unchanged. Prop art and masks come from the definitions exported
to tools and generators.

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

[map-events]: #map-worker-messages
[net-events]: #client-and-host-messages

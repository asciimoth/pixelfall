# Pixelfall Lua API

## Startup

Each process runs the game directory's `init.lua` once before starting a
session. This includes hosts, joining clients, solo games, replays and headless
runs. Joining clients read the game name and their local window settings.
Pixelfall keeps the LuaJIT state until the session ends. Callbacks share
globals, loaded modules and captured local variables with the startup script.

Only run games you trust. Scripts have access to the LuaJIT standard libraries.
In startup scripts and callbacks, relative paths in `io.open` and `dofile` start
in the game directory. `require("settings")` looks for `settings.lua` and then
`settings/init.lua` there. Pixelfall sets `package.path` to
`./?.lua;./?/init.lua` and clears `package.cpath`. Paths passed to `--record`
and `--replay` use the launch directory.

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

| Callback                                 | Runs on                        |
| ---------------------------------------- | ------------------------------ |
| [`game.on_role(role)`](#role-callback)   | Host and client, even headless |
| [`game.on_world(seed)`](#world-callback) | Host, even headless            |
| [`game.on_window()`](#window-callback)   | Host and client with a window  |

The callbacks run in the order shown. Solo games and replays use the host role
because they run the simulation locally.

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
- `game.random_bytes(seed, index, count)` returns a string of `count` bytes for
  an integer count from 0 through 65,536. Each byte is the high byte of one
  draw, starting at `index` and advancing by one modulo 2^64.
- `game.random_grid(seed, x, y, width, height, choices [, bits])` returns a
  row-major byte string. For each coordinate starting at `(x, y)`, it uses the
  low `bits` of the `seed_xy` draw (1 through 64, default 64). Pass an integer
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
  Both byte operations accept empty data.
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

    game.texture_load("spray", "assets/spray.png", 7)

    local pixels, w, h = game.texture_read("assets/spray.png")
    local small = game.texture_resize(pixels, w, h, 6, 5)
    local id = game.texture_add("small", small, 6, 5)

    game.log("info", "Small stamp", game.texture_info(id))
    game.texture_remove(id)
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

These functions require the host role. Names are unique, case-sensitive strings
of 1 to 63 bytes without NUL. IDs are integers from 1 to 65,535. Omit `id` for
the next unused ID starting at 42, or supply a specific unused ID to populate a
[world slot](#world-texture-slots). The catalog holds up to 4,096 live images.
Each dimension must be from 1 to 65,535 with at most 65,536 pixels in total.

- `game.texture_add(name, pixels, width, height [, id])` copies an image into
  the catalog and returns its ID. Supply exactly `width * height` bytes in
  row-major order. Each byte must be zero or pass `game.texture_is_paint`.
- `game.texture_load(name, path [, id])` reads a PNG using the same rules as
  `game.texture_read`, registers it directly from native memory and returns its
  ID. It creates no Lua pixel string.
- `game.texture_remove(key)` removes an image by name or ID. It returns true on
  removal or false if absent. Clients that received the image retire it over the
  same ordered channel. A name can be reused immediately. A retired ID stays
  unavailable for the session so delayed views cannot display the wrong image.

Invalid arguments, wrong roles, duplicate names, used IDs, exhausted capacity
and loading or allocation failures raise Lua errors and leave the catalog
unchanged. Images are immutable. Remove an image once its consumers, including
sleeping regions and checkpoints, no longer need it. Replays require the same
game assets and deterministic setup. Recordings contain inputs and references,
so keep gameplay masks independent of local window callbacks.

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
  joining. It returns false for a known retired ID and true otherwise. Duplicate
  requests coalesce. The host can register the image later. Use
  `game.texture_info` to check arrival.

### World texture slots

The engine uses the following IDs regardless of their catalog names. Other IDs
are available to scripts. The demo assigns the slots in
[`assets/init.lua`](demo/assets/init.lua),
[`assets/procedural.lua`](demo/assets/procedural.lua) and
[`assets/flash.lua`](demo/assets/flash.lua).

| ID    | Use           | Sampling                                          |
| ----- | ------------- | ------------------------------------------------- |
| 1     | Wood grain    | Tiles over the original prop bounds               |
| 2     | Barrel        | Scales to the geometric mask                      |
| 3     | Fir           | Scales to the placement size and defines the mask |
| 4     | Bomb          | Scales to 11 × 11 and defines the mask            |
| 5     | Arrow         | Scales to 9 × 3 with a solid tip at (8, 1)        |
| 6     | House         | Requires 56 × 48                                  |
| 7     | Spray stencil | Scales to 13 × 11                                 |
| 8–25  | Sky           | Requires 240 × 240 per tile                       |
| 26    | Player robe   | Scales to 11 × 12, facing right                   |
| 27–41 | Explosion     | Requires 97 × 97 per frame                        |

Sky tiles fill six columns by three rows, left to right from the top. Scaling
samples the nearest source pixel at each destination cell center. Zero leaves
the underlying material or gradient visible. Missing or empty masks skip
placement, a missing tip disables shots and an absent stencil leaves surfaces
unchanged. Existing pieces retain their physical masks.

In flight, an arrow uses `t` for feathers, `b` for the shaft and `S` for the
point. Other opaque pixels show the metal edge or its flame. A landed arrow uses
the original colors. A blinking bomb keeps `#` as its outline and flashes the
other opaque pixels.

An explosion plays slots 27 through 41 in order, holding each frame for two
ticks. Transparent pixels and missing frames leave the scene visible. The host
sends visible explosion pixels with each view so clients can display the effect
immediately.

The robe uses palette bytes `#` for the outline, `C` for the player's color, `d`
for shadow and `S` for highlights. Other inks keep their palette colors. The
viewer mirrors and animates the robe and draws a solid player marker while the
image is missing.

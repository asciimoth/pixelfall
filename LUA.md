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

| Callback                               | Runs on                            |
| -------------------------------------- | ---------------------------------- |
| [`game.on_role(role)`](#role-callback) | Both, including headless processes |
| [`game.on_window()`](#window-callback) | Both, when a local window opens    |

The callbacks run independently on the host and each joining client. Solo games
and replays use the host role because they run the simulation locally.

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

## Startup helpers

These functions run locally wherever `init.lua` runs. They have no shared state.
Pass seeds explicitly. During startup, `game.seed` holds only the value assigned
by the script. The engine chooses the session seed later.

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
strings only. The startup API does not register images with a session.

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

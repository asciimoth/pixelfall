# Pixelfall Lua API

## Startup

Each process runs the game directory's `main.lua` once before starting a
session. This includes hosts, joining clients, solo games, replays and headless
runs. Joining clients read the game name and their local window settings.
Pixelfall copies the settings and closes the LuaJIT state before play begins.

Only run games you trust. Scripts have access to the LuaJIT standard libraries.
Relative paths in `io.open` and `dofile` start in the game directory.
`require("settings")` looks for `settings.lua` and then `settings/init.lua`
there. Pixelfall sets `package.path` to `./?.lua;./?/init.lua` and clears
`package.cpath`. Paths passed to `--record` and `--replay` use the launch
directory.

## Settings

The global `game` table provides settings and engine functions during startup.
It is available in `main.lua` and the modules it loads. Assign settings as in
the [demo](demo/main.lua).

```lua
game.name = "Pixelfall"
game.title = "Pixelfall demo"
game.seed = 57017
```

Pixelfall uses the final value of each setting. Omit an optional setting or
assign `nil` to use its default.

- `game.name` identifies the game built on Pixelfall and is required. Supply a
  string of 1 to 255 bytes without a zero byte. The host disconnects joining
  clients whose game name differs. The comparison is case-sensitive.
- `game.title` sets the local window title. Supply a string of 1 to 255 bytes
  without a zero byte. The default is the final value of `game.name`.
- `game.seed` sets the default seed for a new world. Supply a nonnegative
  integer below 2^53 or a decimal string from `"0"` through
  `"18446744073709551615"` for the full unsigned 64-bit range. The `--seed`
  option takes precedence. If both are absent, Pixelfall picks a random seed.
  Joining clients use the host's world and replays use the recorded seed.

To use a value returned by a module, assign it on `game`, for example
`game.seed = require("settings").seed`.

Assigning an unknown field on `game` or assigning to `game.log` raises a Lua
error at the assignment. A missing `main.lua`, an uncaught Lua error, an invalid
setting value or a non-`nil` return from `main.lua` stops startup. Pixelfall
logs the error.

## Logging

`game.log(level, value, ...)`

Write one line to the local engine log during startup. Pass a case-insensitive
level (`debug`, `info`, `warn` or `error`) and one or more Lua values. The
engine applies the same log threshold as for C messages. The function returns no
values. An invalid level or a missing value raises a Lua error.

For example, place this call in `main.lua`.

```lua
game.log("info", "Starting", { spawn = { x = 12, y = 30 }, ready = true })
```

The logger separates values with spaces, escapes control characters and quotes
strings inside tables. It prints each table entry as `[key] = value` in Lua's
iteration order. It expands tables up to eight levels deep, marks cycles with
`<cycle>` and uses `...` for deeper tables. Functions, threads, userdata and
LuaJIT cdata appear as type names such as `<function>`. Messages over 4,095
bytes end with `...` at a UTF-8 character boundary.

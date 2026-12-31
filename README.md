# pixelfall

Pixelfall is a work-in-progress C17 game engine for shared, destructible pixel
worlds. The resizable viewer supports solo and LAN play.

Head east from the starting tank, cross the lake and sand quarry, then follow
the marsh walkway to the cistern. Cut the wooden plug under the cistern to flood
the dunes.

Press **F** and fly up with **W** to find two floating islands, one above the
right-hand starting tank and one above the marsh. The catch basins, lake and
marsh extend deep underground. Hold **S** to dive, or descend the bottomless
shaft between the last two dunes.

Head west through the fir forest to find the timber mine entrance at x = −772,
just before the castle ruins around x = −1,216. Follow the steps down and fly
through the caves to find mushrooms, hanging vines and sand-bottomed ponds.
Deeper down, look for coal in the red stone and watch out for lava.

The fixed terrain in the 3,200 × 1,152 starting area comes from a
[map image](demos/default/map/room.png). Head east past the dunes for a shallow
sea over sand and stone. Above the islands the sky continues indefinitely. Below
the starting area, the shaft cuts through solid stone. The host generates
terrain as you explore, up to the limits of signed 32-bit cell coordinates on
each axis. Edits persist in memory for the session.

Play alone or with up to four friends on a trusted LAN. The host runs the full
simulation at 60 ticks per second. Each remote player receives a
[stream of nearby tiles](#stream-a-local-view). Local sharing, explicit LAN
games and scripted tests all use this protocol.

## Run

On **64-bit Windows** (x86-64), extract the entire Windows package and open
`pixelfall.exe`. Keep the DLLs and the `demos`, `etc` and `share` folders beside
it. Install a graphics driver with Vulkan support for windowed play. To build
from a checkout, see [Build for Windows](#build-for-windows). In PowerShell, run
these commands from the extracted folder.

```powershell
.\pixelfall.exe list
.\pixelfall.exe run default --solo
.\pixelfall.exe run default --headless --ticks 120
```

On x86-64 or AArch64 Linux with Nix flakes enabled, run the following from the
repository root.

```sh
nix develop
make help
make build
pixelfall
```

With no arguments, `pixelfall` opens the game launcher. Hover over a game to
preview it. Use the **arrow keys**, **WASD**, or **HJKL** to move through the
list. Up and left select the previous game. Down and right select the next.
**Home** and **End** jump to the first and last games. Scroll over a long
description or use **Page Up** and **Page Down** to read it.

Click a game or press **Enter** on the selection to start it in the same window,
keeping its size and position. Games open independently even when a host is
running. In games with a lobby, choose **Join** or **Join LAN** to connect.
Exiting a game returns to the launcher with that game selected. Press **Escape**
from the launcher to close Pixelfall. If you start a game with `pixelfall run`,
exiting the game closes Pixelfall.

`make run` launches `build/pixelfall run default --debug`. It always passes
`--debug`, which sets [`game.debug`](LUA.md#settings) for that process. Use
`make list` to see the available [examples](#demos) and `make lookup GAME=grove`
to print a game's directory. Try `make run GAME=grove ARGS="--solo"` or run your
own game with `build/pixelfall run ./path/to/game`. The directory must contain
an `init.lua` file.

The default demo opens a [lobby](demos/default/menu.lua) with a preview of the
world's sky. Press **Enter** to play solo. Click the seed to replace it and
press **Enter** to apply it, or press **R** to roll a new one. **Tab** and
**Shift+Tab** move between fields. **Ctrl+C** copies the field, **Ctrl+V**
pastes and **Escape** cancels an edit. To play together, choose **Host**, then
run `make run` in another terminal and click **Join LAN** beside the lobby name.
The [LAN browser](#game-menus-and-lobbies) also works between computers. Up to
four guests can join. Choose **Start World** to bring everyone into the world.
Compatible guests who join during play enter the running world automatically.

In a shared world press **F2** to see the players. The host can kick guests from
the roster. **Escape** closes the roster, returns from play to the lobby or
exits the game from the lobby. When the host ends a world, everyone returns to
the same lobby for the next launch.

The lobby starts with a random seed unless you supply one, for example
`make run ARGS="--seed 42"`. The `--seed` option accepts decimal integers from 0
through 18446744073709551615. Look for `Game seed=N` in the startup log to
reproduce the starting world.

A joining viewer uses the host's world, and a replay uses the seed stored in the
recording. To reproduce player actions and map delivery timing too,
[record the session](#record-and-replay). The
[seed hierarchy](docs/pixelfall-architecture.md#seed-hierarchy) explains how to
reproduce a single feature in a different world.

Use `make run ARGS="--direct"` to skip the menu and use the demo's development
seed of 57017. Games without a menu and `--direct` runs start independently. To
share a direct co-op game on this computer, pass `--local` in each terminal. For
example, run `make run GAME=courier ARGS="--local"` twice. The first copy hosts
on loopback UDP 24680 and the next tries to join that port. Use the same game in
both windows. If the port is in use by another session, set `PIXELFALL_PORT` to
a free port in both terminals. For a menu game that supports direct play,
combine `--direct --local`. Press **F8** to open the
[Lua console](#lua-console). Run `build/pixelfall --help` for all options.

Pass Pixelfall options through `ARGS`. For example,
`make run ARGS="--host 24680"` starts a host and
`make run ARGS="--headless --demo --ticks 120"` runs a short simulation without
a window.

Hosts, solo games and replays use up to five threads by default, including the
main thread. The default respects the process CPU affinity mask and falls back
to one thread if worker startup fails. Use `--workers N` to request 1–8 threads
explicitly. For example, `make run ARGS="--host 24680 --workers 4"` uses four.
Use `--workers 1` for serial execution. You can record and replay with different
counts. Joining clients leave simulation to the host.

The [host worker pool](docs/pixelfall-architecture.md#host-worker-pool) shares
work across busy physics scenes, separate player grids and outgoing views. Light
scenes can still spend most of their time on one core.

Pixelfall writes session logs to stdout. Each line starts with a UTC timestamp
and a severity, for example
`2026-12-20T10:30:00.123Z INFO Listening on UDP 24680`. Use
`make run ARGS="--log-level warn"` to show only warnings and errors. The levels
in increasing severity are `debug`, `info` (default), `warn` and `error`. Use
`off` to silence logs. Set `PIXELFALL_LOG_LEVEL` for a default across runs.
`--log-level` takes precedence. Session totals and replay digests appear at
`info`.

### Game catalogues

A catalogue is a directory of games. Each immediate subdirectory gives a game
its case-sensitive ID. Pixelfall lists IDs once in sorted order and prints the
winning absolute path for `lookup`. Neither command runs Lua. Only run games
from catalogues you trust.

```sh
export PIXELFALL_PATH="/var/games;$HOME/demos"
build/pixelfall list
build/pixelfall lookup grove
build/pixelfall run grove --solo
```

Put `game.json` beside `init.lua` to configure startup and the listing. The
optional name, glyph and description are strings. The launcher follows the same
ID order as `pixelfall list` and uses the ID when the display name is missing.
It reads metadata without running Lua.

```json
{
  "name": "The Depths",
  "glyph": "assets/lantern.png",
  "description": "Dig beneath Pinebridge and drain underground reservoirs."
}
```

The launcher draws one optional `glyph` beside the name. Use a PNG path relative
to the game directory, without symbolic links or `..` components. For crisp
results, use a 17×17 image with a transparent background, like
[Afterglow's glyph](demos/afterglow/glyph.png). The launcher fits images up to
256×256 into that space while preserving their proportions. If the field is
absent or the image cannot be loaded, the name gets the full tile.

`list` prints `depths (The Depths)` followed by the description, indented two
spaces on each line. Descriptions wrap to the terminal width. Redirected output
keeps explicit line breaks without adding wraps. Missing or invalid metadata
leaves the ID available. Use the ID for `lookup` and `run`.

The last catalogue containing the ID wins. On Windows, Pixelfall checks `demos`
beside the executable, then `%LOCALAPPDATA%\Pixelfall\games`, then absolute
directories in `PIXELFALL_PATH` from left to right. In PowerShell, use
`$env:PIXELFALL_PATH = 'C:\Games;D:\My games'`. Direct paths like
`.\pixelfall.exe run 'D:\My games\grove'` bypass the catalogue. Inside game
scripts and metadata, use forward slashes for assets such as `map/room.png`.

On Linux, Pixelfall checks the following locations in order.

1. `demos` beside the executable.
1. `/usr/share/pixelfall/games` for packaged games.
1. `$XDG_DATA_HOME/pixelfall/games`, using `$HOME/.local/share/pixelfall/games`
   when `XDG_DATA_HOME` is unset, empty or relative.
1. `$HOME/.pixelfall/games`.
1. The absolute directories in `PIXELFALL_PATH`, separated by semicolons, from
   left to right.

The Linux development shell and Make append the repository's absolute `demos`
path to `PIXELFALL_PATH`, so the local examples take priority. In Make, `GAME`
defaults to `DEMO`, which defaults to `default`. A direct path such as
`./grove`, `../grove`, `demos/grove` or `/var/games/grove` bypasses discovery.

To expose only selected subdirectories, put a `games.json` file at the root of a
catalogue.

```json
{"games": ["grove", "chat"]}
```

Each entry must be a single directory name. An empty array exposes no games.
Pixelfall skips absent optional catalogues. Unreadable catalogues, missing paths
in `PIXELFALL_PATH` and invalid manifests produce warnings on stderr. A missing
name causes `lookup` and `run` to exit with an error.

## Game menus and lobbies

Games opt into menus and networking independently in `game.json`. Both settings
default to false. Only a literal JSON `true` enables either one.

```json
{
  "name": "Open Sky",
  "menu": true,
  "coop": true
}
```

With coop off the engine opens no game socket and rejects `--host`, `--join` and
`--local`. With just coop on, games support the [local sharing workflow](#run).
With a menu, Pixelfall waits to initialize gameplay until launch. Use `--solo`
for a private game or `--host PORT` and `--join IPv4 PORT` to open a lobby
directly. The built-in screen starts offline by default.

Try `make run GAME=menu`. Click the seed and type a replacement, or press **R**
to reroll. Press **Enter** to commit a field. On a trusted LAN, choose **Host**
to listen on all interfaces on the displayed UDP port. Open the same game in
another window and click **Join LAN** on the suggested lobby. If several hosts
appear, use the numbered arrow to cycle through them. To join manually, enter
the host's IPv4 address and game port and choose **Join**. Press **Start** to
launch with compatible waiting peers.

Hosts advertise by default, including during play. Toggle **List host** before
hosting or **LAN on/off** in the lobby to change this. Hiding a lobby stops
announcements and leaves manual joining available. A listing expires after six
seconds without an announcement. Use `--solo` to skip discovery and networking
entirely.

- `--lobby-name "Friday night"` replaces the computer hostname in announcements.
  Use 1–64 printable ASCII characters with at least one non-space character.
- `--no-advertise` starts with host announcements disabled.
- `--broadcast IPv4 PORT` sets the discovery destination, which defaults to
  `255.255.255.255` on UDP 24681. Use the same broadcast address and discovery
  port on all peers. Keep this port separate from the game port. Pixelfall also
  broadcasts on loopback for games on the same machine. To limit discovery to
  one Linux computer, try `make run ARGS="--broadcast 127.255.255.255 24681"`.

Offline menus send empty discovery requests. Suggestions match the Pixelfall
lobby protocol and the game name in `game.json`. Admission still checks gameplay
compatibility. If the network blocks broadcasts, join manually.

During play the host sees a count beside **F2** when someone is waiting. Press
**F2** to open the roster. The host can kick peers or admit late arrivals with
**Play** or **Watch**. **Escape** closes the roster or returns to the menu. A
host returning keeps the group together. A client returning leaves the group.

The [Lua menu API](LUA.md#menus-and-admission) covers custom screens, launch
parameters, mode support, role changes and data transfer. The built-in headless
host immediately starts its first mode. Use a custom `menu.lua` to wait for a
group. Recording, replay and benchmark scenes require a direct launch. Only use
`--direct` for games whose `init.lua` works without the `menu` API.

The default demo's headless host starts its world immediately and admits
compatible guests during play.

## Demos

Each directory in [demos](demos) is a complete game. Copy one anywhere to
experiment with its scripts and assets. For a new game, start with
`demos/minimal`. Its entire script is `game.name = "Minimal"`.

- [menu](demos/menu) uses the built-in lobby with a blank world and an in-game
  roster.
- [arena](demos/arena) opens Solar Relay. Choose a mode with **Left** and
  **Right** and click the charge length to change difficulty. The host's choices
  persist between games. Press the highlighted arrow key to repair all three
  circuits in Story while guests wait. Choose **Host** or **Join** for
  multiplayer. The host accepts the first answer to each signal and ignores
  later answers to the same signal. In a duel, the first compatible challenger
  plays and another spectator takes a vacant seat. In teams, a full charge
  eliminates a rival. A miss eliminates you. New and eliminated pilots watch
  until the next round. Between rounds press **T** to switch teams. The host
  presses **Enter** to restart.
- [default](demos/default/init.lua) includes the [full controls](#controls) for
  exploring and editing the world.
- [grove](demos/grove/init.lua) lets you plant trees. Press **Tab** to switch
  from Sand to Sapling. Click just above the ground to plant and right-click to
  cut.
- [minimal](demos/minimal/init.lua) opens an empty world with no controls or
  character.
- [movement](demos/movement/init.lua) samples held keys and handles single
  presses. Hold **A** or **D** to walk, press **Space** to jump and **R** to
  respawn.
- [courier](demos/courier/init.lua) races across
  [rooftops](demos/courier/roofs.lua). Press **Space** on the gold strips to
  clear the gaps. Each delivery reverses your direction. The host steers each
  runner through `world.input`. Try `make run DEMO=courier ARGS="--solo --demo"`
  to see a runner check the terrain ahead with `world.cell` and jump
  automatically.
- [water](demos/water/init.lua) uses `window.press` to pour water. Left-click
  above the ledge.
- [reservoirs](demos/reservoirs/init.lua) runs four pumps without spawning a
  character. Click inside a tank to set its target depth. The numbers below each
  tank show measured and requested depth in cells. The host uses
  [work slices](LUA.md#low-priority-work) to check one tank per tick and counts
  water in both chunks of the tank.
- [spillway](demos/spillway/init.lua) lets you drill holes in water and oil
  tanks. Click above a gold strip to pierce it. Drill at different positions to
  speed up the flow. A [damage handler](LUA.md#damage-events) protects the
  supports and passes hits on the strip to `"carve"`. The meters show liquid
  remaining in each prop. Press **R** to refill all three tanks.
- [salvage](demos/salvage/init.lua) turns your pointer into a magnet. Hold the
  left mouse button to pull three crates over the first wall, under the second
  and into the green bay. Release to drop them. Press **R** to restart. Each
  crate follows the nearest active magnet using `world.apply_force`. Watch a
  delivery with `make run DEMO=salvage ARGS="--solo --demo"`.
- [gallery](demos/gallery/init.lua) is an archery range. Click to fire and aim a
  little above the target to allow for gravity. The first arrow to hit scores a
  point. The [target](demos/gallery/props.lua) explodes on impact or after three
  seconds, and `world.on_prop` starts the next round. Run
  `make run DEMO=gallery ARGS="--local"` in two terminals to compete or try
  `make run DEMO=gallery ARGS="--solo --demo"`.
- [halves](demos/halves/init.lua) challenges you to split three
  [vases](demos/halves/vases.lua) into equal pieces. Click at the height where
  you want to saw through each vase. The host counts the pixels in each fragment
  after the cut. A smaller difference is better. Press **R** after all three
  cuts for the next set. Try `--demo` to see how to find the best cut from the
  vase texture.
- [hud](demos/hud/init.lua) lets you customize the cursor with
  [Lua widgets](demos/hud/widgets.lua). Pick a shape and color, drag the radius
  slider and toggle tint or the minimap. Click **Reset defaults** to start over.
  Press **H** to collapse the panel or **M** to toggle the minimap. Use **Tab**
  and **Shift+Tab** to move focus, **Enter** or **Space** to activate a control
  and **Left** or **Right** to adjust the slider.
- [drawing](demos/drawing/init.lua) is a local sketchpad. Edit the
  [opening sketch](demos/drawing/example.lua) or press **C** for a blank canvas.
  Choose a line, box or ring with **1**, **2** or **3**. Press **Tab** for the
  next color and drag to draw. Press **Z** to undo.
- [afterglow](demos/afterglow/init.lua) builds a pixel-art postcard with
  [editable canvases](LUA.md#editable-canvases). Run
  `make run DEMO=afterglow ARGS="--solo"` and press **Space** for another
  landscape, **H** to shift the palette, **D** to toggle dithering and **P** to
  pause or resume the moving reflection. Press **Escape** to quit.
- [circles](demos/circles/init.lua) generates animated
  [magic circles](demos/circles/seal.lua) from a seed. Try
  `make run DEMO=circles ARGS="--solo --seed 15"`. Click a preview or press
  **Left** or **Right** to browse. Click the center or press **Space** to cast.
  **C** cycles colors, **P** pauses or resumes animation and **H** hides or
  shows the controls. Each window browses independently. Use the displayed seed
  to revisit a design or add `--demo` to cast and advance automatically.
- [quilt](demos/quilt/init.lua) turns an 8 × 8 design into a shared prop. Choose
  a color below the patch, drag to paint and click a square on the quilt to
  stitch it in. Right-click a square to sample its design. **C** and **V** copy
  and paste a patch as JSON through the system clipboard. Try `--demo` to fill
  the quilt with mirrored patterns.
- [previews](demos/previews/init.lua) shows blocked placements with red stripes.
  Click to drop a box. Press **Tab** to preview paint on a surface, then click
  to apply it.
- [timers](demos/timers/init.lua) drops sand on a repeating timer. A second
  timer stops the stream after five seconds.
- [depths](demos/depths/init.lua) layers seeded hills, caves, dungeons and
  buildings with water reservoirs, loose sand and
  [biome props](demos/depths/props.lua). Break the rock under the pond west of
  Pinebridge to drain it. Dig through the deck just left of the gap to drop a
  section of the bridge. Fly down through the bridge to the Mint. Follow its
  lowest gallery west to the reef or east to the foundry. Run
  `make run DEMO=depths ARGS="--solo"`. Press **1–4** to jump between
  Pinebridge, the Mint, Glass Reef and Red Foundry. Fly with **WASD**, hold the
  left mouse button to dig or the right button to pour water. Add `--demo` for a
  tour.
- [terrain](demos/terrain/init.lua) generates rolling hills from a seed. Try
  `make run DEMO=terrain ARGS="--solo --seed 7"` to change their heights.
- [survey](demos/survey/init.lua) samples underground
  [oil and water layers](demos/survey/strata.lua). Click a site to load four
  chunks and extract an 8 × 256 core. The numbers below it count oil and water
  cells. Hover over a layer to read its material and world coordinates. Try
  `make run DEMO=survey ARGS="--solo --demo --slow-chunks"` to scan all eight
  sites as the terrain loads.
- [chat](demos/chat/init.lua) shares a room transcript. Run `make run DEMO=chat`
  in two or more terminals. Type a message and press **Enter** to send it. Use
  **Tab** or click to change focus. Drag or use **Shift** with the arrow keys to
  select text. Click a formatting button or use **Ctrl+B** for `**bold**`,
  **Ctrl+I** for `*italic*`, **Ctrl+U** for `__underline__` or **Ctrl+Shift+X**
  for `~~strike~~`. With no selection, type inside the inserted pair and press
  the shortcut again to continue outside it. You can also type markers directly
  and nest them as in `***both***`. The draft previews formatting. Sent messages
  hide paired markers. Escape a literal marker with a backslash. The
  [Lua field](demos/chat/field.lua) uses the built-in
  [UTF-8 library](LUA.md#utf-8-library) to keep graphemes intact when truncating
  a paste. It supports IME composition, clipboard shortcuts, undo and redo.
  Press **Escape** to cancel composition or exit. The header counts UTF-8 bytes
  as you type, including markers. A warning appears if typing or pasting exceeds
  the 120-byte limit. The host validates each line and shares the latest 24
  entries, including peer join and leave notices. The header shows how to load
  [game fonts](LUA.md#game-fonts) from a TrueType file and a PNG grid.
- [sonar](demos/sonar/init.lua) gives your team four pings to find a hidden
  beacon. Click a cell to see its distance in horizontal plus vertical steps.
  Green cells match every clue. Ping the beacon to win and press **R** after a
  round to play again. The host keeps the answer in
  [script state](LUA.md#script-state) and publishes the clues on one topic. Try
  `--demo` to see how two corners pinpoint the beacon.
- [messages](demos/messages/init.lua) shows requests and replies in a
  [live log](demos/messages/monitor.lua). Press **P** in the host window for a
  local ping. The host pings connected clients every two seconds. Run
  `make run DEMO=messages ARGS="--local"` in two terminals to see a client greet
  the host, get a private reply and respond to broadcasts. Press **Space** to
  pause or resume the display while messages keep flowing.

Close the window to exit any demo. Use the same demo in each window of a shared
session. The `--demo` flag requests automatic controls in games that implement
them.

## Configure a game

Each gameplay run loads the game's `init.lua` once with LuaJIT. Only run games
you trust. Scripts have access to the LuaJIT standard libraries. Pixelfall also
[bundles UTF-8, LPeg, table and buffer helpers](LUA.md#bundled-lua-libraries)
for game scripts. The [Lua API](LUA.md#namespaces) provides global tables such
as `game` for the session, `window` for local controls and drawing, and `world`
for simulation queries and edits.

Set the required game name in `init.lua`. Multiplayer requires the same name on
the host and client. The window title defaults to the game name. Scripts can
update it whenever the window is open by assigning `window.title`. The default
world seed is optional.

```lua
game.name = "My game"
window.title = "My world"
game.seed = 42
```

Define the game's [materials and interactions](LUA.md#defining-materials) in
shared startup code. Both roles need the same catalog. The host runs motion,
mixing, heat and reactions in C. The [default game](demos/default/materials.lua)
uses material tags to let acid eat through steel and wood in terrain and props.
Map layers use the same names for terrain, liquids and
[exact PNG colors](LUA.md#layer-order-and-replacement).

Load static textures in `game.on_role` when the role is `"host"`. The
[demo catalog](demos/default/assets/init.lua) registers seven PNG files from
`demos/default/assets`. Once the world seed is known, `game.on_world(seed)`
[generates the wood grain and sky](demos/default/assets/procedural.lua) and
[explosion frames](demos/default/assets/flash.lua) in Lua. Joining clients fetch
images from the host on demand. Bind shared textures by
[role](LUA.md#world-texture-bindings) at startup. Use
[reusable handles](LUA.md#managing-texture-lifetimes) for anonymous or named
images and props during play.

The default game defines [props and projectiles](demos/default/props.lua),
[toolbar positions and size variants](demos/default/tools.lua), and
[the map](demos/default/map/terrain.lua) in Lua. The host compiles
[map layers](LUA.md#map-generation) into C operations on the main thread. Games
can start with one PNG by calling `world.map_generator("map.png")` in
`game.on_world`. Omit the call for empty terrain.
[Depths](demos/depths/world.lua) combines procedural layers with images drawn in
Lua and a single scripted landmark. Map callbacks share the host's modules and
state. Replacing the plan during play affects only future generation.

Each game owns its [controls and drawing](LUA.md#local-controls-and-drawing).
The demo handles
[keys, mouse gestures and automatic play](demos/default/controls.lua) locally.
Its [HUD](demos/default/hud.lua) places the minimap, lays out the
[toolbar](demos/default/palette.lua) and draws
[cursors](demos/default/cursors.lua). Omit these modules for a bare world. A
game can run without tools, a player character or even an Escape binding. The
[cursor test](tests/ui/init.lua) uses Escape to switch to a team view.

Use [gameplay callbacks](LUA.md#gameplay-callbacks) to inspect loaded chunks,
control players and respond to lobby changes. Hosts can
[request terrain](LUA.md#requesting-chunks) before anyone enters the world,
check for obstacles and
[place, move or remove characters](LUA.md#placing-and-removing-characters). They
can also schedule [tick timers](LUA.md#tick-timers), place and cut materials and
props, and apply forces to props. Joining clients can inspect confirmed views,
submit local inputs and
[exchange events with the host](LUA.md#client-and-host-messages). Use
[public topics](LUA.md#public-state) for values that late joiners need. Both
peer messages and public topics carry Lua values in Pixelfall's compact binary
format. Scripts on the host and client can also
[encode and decode data](LUA.md#data-serialization) in this format or use JSON
to exchange data with other applications.

[Grove](demos/grove/init.lua) pairs a [map generator](demos/grove/terrain.lua)
with a [placement tool](demos/grove/controls.lua). Use **A** and **D** to walk,
**W** to jump and **R** to respawn. The host can release the original handles
while the generator and the Sapling tool keep using their definitions.

## Lua console

Press **F8** in any game to open or close the [Lua console](LUA.md#lua-console).
It works without `--debug`. The world keeps running while the console takes
keyboard and mouse input. **Escape** also closes it. Reopen it to resume your
draft, history and output, including anything the game printed while you played.

Type `game.name, net.lobby.tick` and press **Enter** to see both results. Try
`p = world.player[net.lobby.slot]` and then `p` to inspect your player. Commands
share the running game's globals. Only enter code you trust.

To inspect collisions, run `window.debug_render = not window.debug_render` and
close the console. **F4** does the same in the default demo. The overlay starts
off even with `--debug`. It only affects your window. You can keep **F3**
metrics open alongside **F4**. On narrow windows the minimap moves below the
collision readout.

- Dotted lines mark 64 × 64 chunk borders. Blue marks active chunks on the host
  and live chunks on a client.
- In solo play, on a host or during replay, green outlines trace Box2D shapes.
  Slanted edges follow hills and supported sand. Short steps, overhangs and thin
  details can appear as rows of rectangles. Powder passes through rooted firs,
  and detached pieces collide with terrain and powder. Yellow squares mark
  contact points and red lines show their normals. The panel shows the camera
  center in world cells, shape and contact point counts, active chunks and step
  time.
- A joining client shows the edges that block predicted movement in green.
  Player boxes turn yellow when grounded and red otherwise. The panel includes
  the confirmed tick and round trip time.

| Keys                           | Action                                    |
| ------------------------------ | ----------------------------------------- |
| Enter                          | Run code or continue an incomplete chunk. |
| Shift+Enter / Ctrl+Enter       | Insert a newline or force submission.     |
| Tab                            | Complete a name or list matching fields.  |
| Up / Down                      | Recall history or move between rows.      |
| Ctrl+Up / Ctrl+Down            | Browse history even in multiline drafts.  |
| Left / Right, Home / End       | Move the caret. Hold Shift to select.     |
| Ctrl+Left / Ctrl+Right         | Move by word.                             |
| Ctrl+Backspace / Ctrl+Delete   | Delete the previous or next word.         |
| Ctrl+A, Ctrl+X, Ctrl+C, Ctrl+V | Select all, cut, copy or paste.           |
| Ctrl+C without a selection     | Cancel the draft.                         |
| Ctrl+Shift+C                   | Copy the latest output entry.             |
| Mouse drag                     | Select text in the draft.                 |
| Wheel, Page Up / Page Down     | Scroll output.                            |
| Ctrl+Home / Ctrl+End           | Jump to the oldest or newest entry.       |
| Ctrl+L                         | Clear output and keep command history.    |

## Controls

These controls apply to the default demo. The arrow marks your player. You start
on the wooden gate and float up to the surface. Use **A** and **D** to
accelerate, **W** to jump from land or water, and **E** to dig under your feet.
Hold **S** to dive back to the gate. Release it to float up again. Release the
movement keys to brake. You can walk up sand slopes and tilted props. A moving
beam or boat carries you along while you stand on it. Use **A** and **D** to
walk across it.

Your character stays upright and can move through other players. Walk into a
loose prop to push it. Moving props can push you back, even while you fly.

Press **R** to return to the western tank. The
[demo script](demos/default/init.lua) looks up to 64 cells above your starting
spot for room if it is blocked.

To travel east, jump out of the starting tank onto its right rim. Jump across
the stone ledge to the next tank and follow the descending steps to the bridge.
On the way back, jump from the bridge onto the lowest step and work your way up.
Jump from the left edge of the highest step into the water.

Resize the window to see more of the world horizontally or vertically. The
camera shows about 246,000 cells (60 chunks by area) at any window size. It
starts at 640 × 384 cells and adapts between 384 × 640 and 896 × 274. More
extreme window shapes have black borders. The scripted `--regions` views stay at
640 × 384.

Your camera eases toward your character's center on both axes. The minimap in
the upper right covers 20 × 12 chunks around the camera. Bright colors show
terrain and liquids in the chunks you can see. Explored chunks fade to their
last known state when you leave and update when you return. Stripes mark
unexplored areas. The map remembers your travels for this session, even while
hidden. Press **M** to hide or show it. The minimap and **F3** metrics panel
block clicks and cuts over the terrain they cover.

Diamonds mark nearby players in their suit colors. They spread apart slightly
when players stand together. Matching corner brackets show each player's view.
Yours follow the camera and appear on top. The strip under the top bar shows
your horizontal view in pale blue.

Each player keeps a 640 × 384 area active with a 128-cell margin on all four
sides, rounded out to whole 64 × 64 tiles. A host script can keep a farm running
without any characters by
[adding an active zone](LUA.md#keeping-world-zones-active). Overlapping areas
share tiles. When a tile loses its last player or zone, it runs for two more
seconds unless the entire grid goes to sleep. Water, fire, particles and props
then pause until the tile wakes up. Queued physical edits can wake their
targets. Paint and Spray only change color. Moving props keep enough space
active to finish each step.

When players spread out, the host splits the simulation between them. You can
still see and edit across the boundary, including painting and grabbing props.
Water and moving props stop at the boundary until the grids reunite. A new prop
must fit entirely on one side.

The host generates 64 × 64 chunks ahead of players on scheduled ticks. A single
request can bring in an entire structure. Look for a large wooden boat in the
left catch basin below spawn, another boat under the bridge and a fir on the
bridge. A pyramid of 15 barrels sits on a wooden shelf just east of the quarry
house. Cut through the shelf to drop them onto the path. There's also a barrel
by the cistern, a box on the marsh walkway and a fir on the eastern island.
Props appear as their chunks load. Your changes persist when you leave and
return.

Start with `make run ARGS="--direct --local --slow-chunks"`, then run
`make run ARGS="--direct --local"` in another terminal to see late arrivals as
the second player. The first window sets the loading speed. Omit `--local` for a
private room. Only the starting tanks are ready immediately. Requests take three
to four simulated seconds to arrive. The first completed request anywhere in the
castle loads all 50 of its chunks together. Blue diagonal stripes mark solid
temporary boundaries. Tools skip the striped cells, so wait for the stripes to
clear before editing there. If the starting area has already loaded when you
join, press **F**, fly above the tanks with **W**, then hold **D** to see new
chunks arrive toward the bridge.

Use **A** or **D** to face left or right. Your player keeps facing that way when
you stop. Press **Q** to kick in the direction you face. You can hit a player as
you pass through them. A kick reaches from head height to three cells below your
feet and sends the other player flying. Kicking a wooden prop on either layer
chips off one pixel and sends a default-size box flying with a small spin. You
can also scatter a little sand from a nearby pile or splash the surface of water
or oil.

On ice, you can push loose props farther. You coast when you release the
movement keys and take longer to turn around. Ice cubes also slide on dry
ground. Oil makes props slip where they touch it and leaves you slippery for
three seconds after you leave it. Touch clean water to regain your grip sooner.
If you touch oil and water together, you stay slippery.

Aim with the pointer and press **G** to shoot an arrow or **Shift+G** to shoot a
burning arrow. Arrows damage players, chip wood and crack stone and ice in the
foreground. They then fall as background props. They stick to walls and sand
until the pixel they hit moves or disappears. Shots have slight spread, curve
downward with gravity and stick at their impact angle. Burning arrows trail
sparks and ignite players and flammable targets, including background props they
pass through. Players hit by a burning arrow take fire damage without bleeding.
Arrows in flight disappear when they leave the active area.

Press **F** to toggle free flight. Use **WASD** to fly and release the keys to
hover, even underwater. Solids and powders still block movement.

The default demo's [Lua damage rules](demos/default/damage.lua) control prop
damage and show the damage you've taken as **DMG**. A kick, a regular arrow hit,
a hard landing or a hit from a fast foreground prop adds one point. You can fall
from one and a half times your jump height without taking damage. Water cushions
harder landings if you're at least three cells deep. Pressing a prop against a
surface is safe. A fast throw or a kick can chip a prop where it hits and even
split it apart.

When your damage exceeds 100, your character dies and your screen shows a
three-second countdown. You watch another living player until you respawn. If
nobody else is alive, the camera stays where you died. You respawn with **DMG
0** in the starting tank or above it if the way is blocked. Pressing **R** while
alive returns you to the tank and keeps your damage total.

Touch fire, embers or lava and you'll keep burning until you touch water, brine
or blood. While burning, you take one point of damage per tick and have a
1-in-50 chance each tick to ignite a flammable pixel or foreground prop you're
touching.

For each point from a kick, regular arrow, hard landing or prop hit, the demo
tries to spray a drop of blood from the hit cell. Blood flows and puts out fires
like water. Red blood particles and blue water particles gradually mix by
swapping places with their neighbors. Blood leaves red stains on rock, wood and
foreground props. Stains move with props when you throw or cut them.

Hover over the room to see the material, prop or player under your cursor. Props
that share the same wood texture appear as **WOOD PROP**.

The toolbar fits as many tools per page as the window allows. Click a tool to
select it. Use the **\<** and **>** arrows or scroll over it to browse more
tools. Press **Tab** or **Shift+Tab** to select the next or previous tool across
pages. **1** through **9** select the numbered tools from any page. For brushes,
use **1** sand, **2** water, **3** rock, **4** wood, **5** fire or **6** oil.
Select **BLOOD** to pour blood. Oil floats on water. Pour more water on top and
it sinks through the oil, then spreads beneath it. Light the oil with fire to
start a chain reaction. Each blast can ignite nearby oil for the next tick. Hold
the left button to paint, the right to erase. Select **MIX** beside **COOL** and
hold the left button to shuffle materials inside the cursor circle. Scroll over
the room to resize the brush. **Space** cuts a circle of radius 16 when the
cursor is in the room. Try it at each end of the wooden gate under the starting
tank. **Esc** returns to the lobby or quits a direct session.

Press **C** for the cutter tools. Scroll over the world to resize the circle,
hold **Shift** for a square and click once to cut. Try painting a wall with
**ROCK**, drawing on it with **PAINT**, then using **CUT OUT** and dragging the
piece with the middle button. The cutter leaves a one-pixel gap inside the
outline so you can pull pieces free. Existing props stay intact.

- **CRACK 4** and **CRACK 16** break each section into large or small shards.
- **SCREEN CRACK** applies the 16-shard cut to the entire visible world
  rectangle in one click. Press **1**, then **Shift+Tab** to select it. It uses
  the crop shown when you click, independent of brush size and shape. The usual
  cut rules apply, including skipping soil and loose matter. Use
  [record and replay](#record-and-replay) to repeat the same cut for benchmarks.
- **ROCK CUT** selects rock. **ICE CUT** selects the frozen tag and leaves loose
  snow in place.
- The cutter skips soil by default. **SOIL CAST** gives it a rock shell with its
  soil texture. **CUT CLEAR** removes soil and non-solids while detaching the
  other solids.

On Linux the viewer needs a Wayland or X11 session, a Vulkan loader and a Vulkan
driver. It loads Vulkan when opening a window. Use `vulkaninfo --summary` to
inspect devices. For software rendering in the shell, run
`VK_DRIVER_FILES="$LAVAPIPE_ICD" make run`.

## Try the material samples

Two glass water bottles sit on the platform below and to the right of the
starting tank. A hard hit cracks the glass and spills the contents. After
**MIX**, the bottle tools place glass bottles filled with water, oil, wine,
acid, or molten potassium salt. Scroll over the room to resize the bottle before
placing it. Larger bottles hold more liquid.

Look above and to the left of the starting tank for a lava boiler. A single
layer of lava heats a steel pipe under the tank's two-pixel steel floor.
One-pixel teeth across the top give the water more surface to touch as the
protective ice melts. Steam rises to the ice ceiling, condenses and drips back
into the tank. Drain the water to see the pipe start melting from the tip.
Refill the tank promptly to cool the remaining steel and resume boiling.

The propane boiler hangs above the raised water basin to the right of the
starting tank. Press **M** to hide the minimap for a clear view. Lava heats the
steel through a four-pixel tip. Boiling propane draws heat from the steel, and
the gas condenses on the ice ceiling and drips back into the pool. Set the
**HEAT** brush to radius 1 and hold it at the center of the steel floor to see
the propane ignite when the steel gets too hot.

Above and to the right of the starting tank, a V-shaped stone hopper holds coal.
Aim **HEAT** at the wooden tip to open it and watch the burning coal fall onto
the ledge below.

Look for a black and lilac pile on the shelf between the boiler and the coal
hopper. Touch the top with **FIRE** or **HEAT** to set off a chain of explosions
that cuts into the shelf.

Below the sand hopper to the left of the starting tank is a propane condensation
chamber. The liquid pool evaporates, the gas rises and condenses against the ice
ceiling, and droplets fall back into the pool.

Look above the sand hopper to the left of the starting tank for four rows of
sample chambers. Press **F** to fly. Use the toolbar arrows or **Tab** to reach
**HEAT**, **COOL** and the material brushes after **BOMB**. Shrink the brush
with the wheel to work inside a chamber.

- The lower row holds coal, wine, steel, rust, lava, acid, salt and molten
  steel, from left to right. Pour coal in the air and ignite it with **HEAT**.
  Some grains scatter sideways as they catch. Powder keeps falling through
  flames, and glowing grains turn to flame at different times, about 1.5 to 2
  seconds after ignition. Wine mixes with water and leaves fewer stains than
  blood.
- Pour water over salt to make brine. Compare cold steel exposed to water with
  steel exposed to brine. The salty side rusts faster. Acid eats through steel,
  soil, wood, beams, boxes, boats and barrels. Acid disappears after about three
  to four seconds of active simulation. Use the acid brush to add more. Each
  tick, an acid pixel touching water has a 1-in-50 chance per shared edge of
  turning into water.
- Hold **HEAT** over steel or place fire or lava against it. Heat spreads
  through the steel, which glows red, orange and finally yellow. Air cools
  exposed faces. Water cools steel even below boiling. **COOL** instantly chills
  solid steel.
- Hot steel spends heat to melt ice and snow, boil water and fuse sand, glass or
  shards into liquid glass. It also ignites fuel.
- Keep heating molten steel to make it glow white and stay liquid longer. It
  mixes with lava at the same density. Air slowly hardens exposed molten steel.
  Water, ice, snow and the **COOL** brush speed up cooling. The steel still
  glows when it solidifies.
- The middle row holds brine, glass, shards, molten glass, liquid propane,
  propane gas and ice. Molten glass hardens in about a second. Liquid propane
  evaporates pixel by pixel between three and four seconds of active simulation.
  The gas condenses on contact with ice or when you apply **COOL**. Both phases
  ignite.
- Cut glass with **Space** or shoot it to make shards. Touch glass, shards or
  sand with lava, or paint over them with **HEAT**. **COOL** hardens the molten
  glass immediately and turns lava into rock.
- The row above that holds snow, limestone, quicklime, slaked lime, mortar, clay
  and brick. Use **HEAT** on loose clay to fire it into solid brick.
- The top row holds soil and potassium salt. **HEAT** or fire melts the lilac
  salt into a pink liquid. Keep heating it to make a vapor that disappears in
  less than half a second. **COOL** turns the liquid back into powder.

### Mix materials

- Layer **COAL** and **POTASSIUM SALT** on a ledge, then sweep **MIX** through
  the grains. The pile stays stable until you light it. Burning coal explodes on
  contact with potassium salt. The molten salt and vapor also detonate coal and
  oil and immediately ignite wood, wine and propane.
- Pour water onto lava to build a rock crust. Each contact turns one cell of
  lava into rock and one cell of water into steam. Brine, blood, ice and snow
  also work. Steam condenses into water on contact with ice or when you apply
  **COOL**.
- Try water on molten glass to shatter it, or on burning coal to recover coal.
  Both release steam. Water puts out flames in a brief puff of mist. Use
  **COOL** to catch the mist as water before it disperses. A flame that burns
  out on its own leaves smoke.
- Use **HEAT** to boil water or **COOL** to freeze it. Cut ice into snow. Heat
  melts both back into water. Salt melts either into brine.
- Heat limestone to make quicklime. Add water to get slaked lime and a puff of
  steam. Mix the slaked lime with sand to set both into solid mortar. Cut mortar
  to get sand back.
- Pour acid on limestone or mortar to neutralize it into brine and release
  carbon dioxide. The gas puts out flames and turns slaked lime back into
  limestone, releasing water. Acid on quicklime produces brine and steam, while
  acid on slaked lime produces brine and water.

## Paint solids and props

Use **4** to build with wood. New wood stays where you place it. Cut both ends
of the gate under the starting tank and the middle falls as a prop, carrying its
paint and anyone standing on it. Even one edge touching rock holds wood in
place. Diagonal contacts give no support. Loose scraps under four pixels
disappear immediately.

Wood catches fire, including the roof, windows and door of the house. Fire
spreads slowly through wood and wooden props. Each burning pixel has a 1-in-24
chance per tick to light each of its four neighbors, so flames leave gaps and
can die out on thin strips. Flames linger near wood, then rise and drift
sideways through open air. Burning pixels on props move with the prop. Burning
or erasing wood removes its paint.

To draw freehand, select **PAINT**. Hold the left button and drag to paint
turquoise on solids or props. Scroll over the room to resize the round brush.
Moving onto the toolbar ends the stroke.

Select **SPRAY** and left-click to stamp a neon heart. The preview shows where
the ink will stick. The stamp is always 13 × 11 pixels and clips to solids and
visible props, even across their edges.

Both tools change only the surface color. You can paint through water, but oil
and flames block the ink. The paint moves with each piece when you cut or throw
a prop. Right-click still erases the material underneath.

## Spawn and throw props

**7** selects wooden beams, and **9** selects a wooden boat with a flat floor
and short sides. The toolbar also has **BOX** and **BARREL**. A barrel is wood
all the way through, including its painted metal hoops. Each barrel holds a
random supply of water, oil or blood. Try nicking a side with a small eraser to
see what drips out. Widen the hole for a faster stream. If you split a barrel,
the pieces share what's left and leak from their own cut edges. Erasing a whole
piece removes its contents too.

Select **STONE** to place a round boulder or **ICE CUBE** for a translucent
block that floats in water. Scroll over the room to change the size. Shoot a
boulder with **G** to split it into two large pieces. Try the same shot on ice
to see the crack branch into up to eight pieces. Chips and tiny fragments turn
into snow. Even a kick with **Q** can shatter ice.

Select **TROLLEY** for an open steel cart you can fill with sand. Its wheels are
part of the same rigid body. Drop a bomb into the trolley to bow the deck
between the wheels and bend the uprights outward. A blast beside the cart can
fold the nearest rail inward and send the cart spinning.

To haul a load, grab near the center of the floor and fly with **WASD**. The
grip steadies the prop, and loose powder and liquid travel with the surface
beneath them. Keep liquid below the rim. It can still flow off a flat beam or
through a hole. Grab near an end to tip the load out.

Try filling the trolley with brine. Its steel rusts faster than in fresh water,
and the rust falls away as powder. Hold **HEAT** over a wheel to watch the steel
glow, spread heat and melt into liquid steel. **COOL** chills the steel and
reveals the paint again. Boulders use the same rock as the walls and withstand
heat and acid.

Wood chips and ice cracks at strength 1. Stone cracks at 2. Steel dents at 3
without losing pixels. Kicks have strength 1, arrows 2 and blasts 4. Impacts
reach strength 2 at 18 m/s and 3 at 24 m/s. You can still cut or erase any of
these materials directly.

These props share the physics of the starting beam in `--beam`. Wooden props
float in water and sink through oil. Props rest on settled sand, even after a
hard throw. You can pour sand onto a resting beam and stack a box on the pile.
Remove the beam and the box falls with the sand. A burning prop can light oil or
painted wood on contact. Water cools the touching part of the prop before the
fire can spread.

1. Select **BEAM**, **BOX**, **BOAT** or **BARREL**. You can also hold **Shift**
   with the beam selected to place a box. Scroll over the room to resize the
   outline and left-click to place the prop. A red outline means the prop won't
   fit. Stripes mark the blocked cells. Foreground props need room clear of
   players. Solid and powder brushes skip cells occupied by a character.
1. Hold **Ctrl** as you left-click to place a dimmer background prop. It falls
   through water, oil, players and all other props. It still rests on solid
   walls and sand, and catches falling sand. You can see and grab it through
   water. Oil hides it. Combine **Ctrl** and **Shift** to place a background box
   with the beam tool.
1. Select **8** to outline available props and other players in your player
   color. When the status bar reads **READY**, hold the **left button** to grab.
   A click that misses can grab the closest available prop within six world
   cells. You can also hold the **middle mouse button** with any tool. Grab near
   the center to lift a prop or near an end to swing it. A player can grab back
   once their holder lets go.
1. Drag and release while moving to throw. Hold still first for a gentle drop.
   Try cutting a beam with **Space** and throwing the pieces separately.

## Drop a bomb

Select **BOMB** and left-click in open space. The bomb starts rolling with a
little random spin and sinks in water, blood and oil. Throw it with the middle
mouse button or kick it with **Q**. It flashes faster as its three-second fuse
runs down. Kicks, impacts, fire, cuts and other bombs leave the shell intact.

The blast clears terrain in a 28-cell radius, chips wood, cracks stone and ice
and bends steel props on both layers. It can ignite wood and oil along the rim.
The same blast cuts solid terrain within 48 cells and launches up to four shards
from each cut region. Soil pieces keep their appearance and use rock as their
shell material. The shock wave launches players, loose props, exposed sand and
liquids within 80 cells. The closer you are, the harder it throws you. The flash
and smoke are purely visual. Like other props, a bomb pauses when its area goes
to sleep.

## Plant and cut firs

Select **FIR**. Scroll to resize the tree, then left-click where you want the
base of the trunk. Firs always grow upward in the background. You can walk
through them, paint them or set them on fire.

For a clean cut, scroll down to a small brush and **right-drag** across the bare
trunk. Any wood still connected to the original bottom row stays fixed, even if
you dig away the ground. The severed top falls as a separate background prop.
Grab it with the **middle mouse button** to swing or throw it.

Severed fir pieces and arrows that have hit something are temporary props. They
disappear when they leave the active area.

## Share the room

Run `make build` on each machine from the same checkout revision. On a trusted
LAN, choose **Host** in the lobby. Guests can click **Join LAN** or enter the
host's IPv4 address and port and choose **Join**. The host chooses **Start
World**. Compatible guests who join after launch enter the running world
automatically.

For a recorded session use `--direct` on all machines. The host runs

```sh
build/pixelfall run ./demos/default --direct --host 24680 --record build/game.pfr
```

Each friend runs the following with the host's IPv4 address. Use 127.0.0.1 for a
second window on the same computer. The chosen UDP port must be reachable. The
protocol has no authentication or encryption.

```sh
build/pixelfall run ./demos/default --direct --join 192.168.1.20 24680
```

You can join or reconnect mid-game, including after a prop breaks. The host
sends a view of the current area and then updates it. Restart the client after a
disconnect to get a fresh view.

Press **Ctrl+C** in the terminal to quit cleanly. A client asks the host to
release its slot before exiting. The host uses ENet to ping idle connections
about once a second. When a player disconnects or times out, their character
leaves the world and their slot becomes available.

**F3** on the host shows the simulation tick, displayed tick, active cells, step
time, round trip time and outgoing application bytes per second. The panel
refreshes every 100 ms while visible. The byte rate starts at zero until the
first second of sampling completes. Use `--direct --record FILE` on the host to
save a full replay and show the hash for the sampled tick.

## Stream a local view

Streaming is automatic. Each window requests its own view shape. When you resize
a joined window, it shows the last confirmed view until the host sends the new
crop. A client downloads the area around its player, including two live tiles
beyond the view on each side. One more ring of tiles waits in the cache. Travel
to load new terrain and evict distant tiles. Explored terrain stays on your
minimap after eviction. **F3** shows the view dimensions and coordinates,
incoming view and texture bytes per second and the number of unconfirmed input
samples.

The host sends textures as walls and props enter your tile cache. It prioritizes
the live area over the outer ring and preloads the Spray stencil when you join.
The client requests the player robe, backdrop tiles and tool previews as needed.
While an image is on the way, you see the underlying material or sky gradient.
Fir and Bomb show a gray box until their outlines arrive. You can still place,
grab, cut and paint props. The next draw uses the downloaded image, including on
a paused view.

Movement, jumps and kicks respond locally for up to eight samples. On a moving
prop the client previews walking relative to the deck. When updates lag, a local
Box2D simulation can advance moving props, their grips and a rider up to eight
ticks. Both previews hold at their limits and expire after a second. The next
update can correct a predicted bounce or pull. Pending brush strokes and cuts
have a temporary tint. The host decides collisions, damage and edits.

When you grab something, you can start dragging before the host confirms the
pickup. If your connection stalls, the host keeps your grip at its last target
for up to eight missed ticks. Walking and painting stop after two missed ticks.

The host sends up to 60 views per second during movement, grabs and flying
debris. Quiet views update at 30 Hz. When a client's queue fills, the host paces
ordinary updates to that client at 30 Hz while views remain in flight. When two
consecutive ticks arrive together, the client can show them on successive draws.
A slow connection or a long host stall can still cause skipped views. Busy areas
use more bandwidth.

Three benchmarks measure how streaming behaves under load.

- `make bench-stream` compares bandwidth near and far from the
  [same breaking beam](docs/pixelfall-architecture.md#measured-application-downlink).
  It counts repeated views and compares the live encoder with direct Zstandard
  compression of the same updates.
- `make bench-replication` compares direct loopback with a delayed, jittery,
  lossy link. The
  [five trials](docs/pixelfall-architecture.md#replication-benchmark) cover a
  stack pulled apart by each player in turn, a ceiling shattering over a flying
  player, a trolley crash and a stack collapsing under falling debris.
- `make bench-replication-stress` runs those trials with a 100 ms base round
  trip, up to 25 ms of added jitter each way, 5% loss, a burst of six dropped
  packets and a 250 ms outage. It checks that the grab lifts the block, that all
  65 requested textures arrive and retire, and that the recovered view matches
  the host. Relay counters are in `build/replication-stress/`.

## Break a burning beam

Run `make run ARGS="--direct --solo --beam"` to start with a beam. Adding
`--demo` turns on the automatic brush and keeps your controls active. A wooden
beam rests on two short rock supports above the full tank on the right. Ignite
the wood with **5**, cut through its middle with **Space** and erase the
supports. Watch the pieces turn as they fall, splash and float back up. The
center gate and hearth still work.

Use `make run ARGS="--direct --solo --beam-test"` to watch the read-only
two-player script. It supplies both players' inputs and cannot be combined with
`--demo`.

For the 30-minute streaming test, use the same build on both machines. Run the
host first. It waits for the first peer at tick zero. Later peers load a local
view at the current tick.

```sh
build/pixelfall run ./demos/default --direct --host 24680 --beam-test \
  --ticks 108000 --record build/beam.pfr
```

On the peer, substitute the host's IPv4 address. Use `127.0.0.1` on one
computer.

```sh
build/pixelfall run ./demos/default --direct --join 192.168.1.20 24680 --beam-test
```

The host runs both scripted players even if a viewer leaves. For interactive
play, use `--beam` on both sides. The host enables controls when the first peer
joins. Add `--headless` on either side to skip rendering.

Check for `tick=108000` on both machines. Viewers report received bytes and
confirmed actions. Only the host and replay compute a full-world digest, rolling
`beam trace` and transfer counts. Compare those values to verify the recording.
Collider and solver times will vary by machine.

Replay the capture with
`build/pixelfall run ./demos/default --direct --headless --replay build/beam.pfr`.
The recording selects the scene. See the
[beam trace](docs/pixelfall-architecture.md#beam-trace) for expected events and
the local restore test.

## Split and reunite five players

Normal play already activates terrain around players. The `--regions` option
runs a separate scripted test with distant rooms and page loading. Each station
uses the starting tanks from the [room map](demos/default/map/room.png) with a
shallow floor for the drain tests and a clear route along the walkway.

Run `make run ARGS="--direct --regions travel --ticks 1092"` to watch the
five-player trace. Five scripted players split into groups of two and three,
spread out to five rooms, leave fires behind and return. The host sends each
viewer a crop for its slot. The host’s bottom bar shows the union of the
players' footprints and the number of frozen pages. Press **F3** for timing and
agreement metrics.

`make bench-regions` compares 840 ticks in one shared room and five separate
rooms, then runs the split trace with a host and four viewers on loopback.
`make test-regions` runs the travel trace with a 100 ms delay on the host's
first cold load. Check `build/regions-split/` and `build/regions-travel/` for
individual logs. The host reports tick costs in microseconds and time spent
advancing abandoned rooms during grace.

To measure the target CPUs, start a host and run the second command on each of
four peers with the host's address. Use the same build and route on all five.
Omit `--headless` to watch each local view.

```sh
build/pixelfall run ./demos/default --direct --host 24680 \
  --headless --regions split --ticks 840
build/pixelfall run ./demos/default --direct --join 192.168.1.20 24680 \
  --headless --regions split
```

The host waits for all four peers. Check the final tick on each client and
compare the host's p99 with the 12 ms target. Repeat with `travel` and 1,092
ticks on the host. Add `--delay-load` to the travel host to exercise the load
stall. These read-only traces do not support room recording. See the
[measurements and scope](docs/pixelfall-architecture.md#five-player-trace).

## Record and replay

Use `--direct --record FILE` to record a solo or hosted world in the default
demo. Press **Esc** to finish writing. Pixelfall waits up to 2.5 seconds for
confirmation of pending edits, jumps and flight toggles. Press **Esc** again to
skip the wait. The terminal reports any unconfirmed edits.

Ordinary play steps the accepted inputs directly. Recording, playback and the
scripted beam and region traces enable per-tick state hashes.

**Replay requires the same engine build and exactly the same Lua code used when
recording**, including the map generator and all required modules. Keep that
version of the game alongside the recording. Playback loads the Lua files from
the game directory, selects the recorded scene and reproduces chunk arrival
times. Playback is read-only. The camera follows the first character with input.
If nobody sends input, it follows the first character in slot order. **F3**
toggles the metrics and **Esc** exits. Replay stops at the first mismatch. Add
`--headless` to check a replay at full speed without a display.

```sh
build/pixelfall run ./demos/default --direct --replay build/game.pfr
build/pixelfall run ./demos/default --direct --headless --replay build/game.pfr
```

For automatic painting, add `--demo` to any player. The **AUTO** cursor shows
the scripted brush. It cuts the gate at the start and every three seconds. Hold
a mouse button to take over until you release it. The demo resumes without
repeating missed cuts from earlier intervals. Without `--demo`, a headless
client watches without sending brush input.

`--ticks N` stops at world tick N, a positive unsigned 64-bit integer. A client
joining after that tick reports an error. A headless solo run requires a tick
limit. A headless host runs at 60 Hz. Add `--loss-test` to the host to skip
individual views and bursts of views. At the tick limit the host sends the final
view to admitted clients and closes the session, including the lobby.

## Development

### Build for Windows

On Windows, open the **CLANG64** shell in [MSYS2](https://www.msys2.org/). From
the repository root, install the dependencies and build the package.

```sh
pacman -S --needed make patch curl tar \
  mingw-w64-clang-x86_64-{clang,binutils,pkgconf,winpthreads,sdl3} \
  mingw-w64-clang-x86_64-{vulkan-headers,enet,zstd,zlib,yyjson,luajit,libpng,pango}
make -j4 windows
make test-windows
./build/windows/pixelfall.exe
```

The first build downloads and checks the pinned Box2D, luautf8 and LPeg
archives. It applies the [friction patch](box2d-friction.patch) and builds
scalar Box2D with floating-point contraction disabled. `make build`, `make run`,
`make list` and `make lookup` use the Windows viewer in this shell.
`make test-windows` runs file, discovery, worker, menu, replay, text and network
recovery tests, launches each bundled demo headlessly and connects two local
processes. The Windows CI job uses the same target.

On Linux, cross-compile with `nix build .#windows`. This uses the pinned
[MSYS2 packages](windows/clang64.sha256) and the flake's Box2D and Lua module
sources. Copy the contents of `result` to Windows. Both builds produce a
self-contained directory with the viewer, runtime DLLs, font configuration,
licenses and demos. Players need no development tools.

On x86-64 Linux, `make wine` builds the Windows package and opens its launcher
using Wine from the flake. The default Wine prefix is `build/wine-prefix`. Set
`WINEPREFIX` to use another one. This target uses the bundled catalogue and
passes `ARGS` directly to `pixelfall.exe`.

```sh
make wine ARGS="list"
make wine ARGS="run default --headless --ticks 10"
```

### Develop on Linux

The development shell puts the checkout's `build` directory first on `PATH` and
adds `demos` to [the game catalogues](#game-catalogues). After `make build`, run
`pixelfall list` or `pixelfall run default` from anywhere in the shell. Each
rebuild is available immediately. The executable embeds the launcher artwork,
the Jersey 10 font and the built-in Lua menu. Run `pixelfall --licenses` to
print the [font license](src/launcher/OFL.txt). The executable statically links
SDL3, the text and image libraries, LuaJIT and its built-in modules, ENet,
Zstandard and Box2D. It uses the system C runtime and loads desktop and graphics
libraries on demand. A Nix build uses its Nix store runtime paths. Install games
separately using [game catalogues](#game-catalogues).

Outside the shell, `nix build` produces `result/bin/pixelfall` and
`nix run . -- run ./demos/default` launches the demo. For direnv, put
`use flake` in a local `.envrc` and run `direnv allow`. The shell supplies GCC,
LuaJIT, luautf8, LPeg, yyjson, libpng, SDL3, Pango 1.56 or newer, Cairo,
Fontconfig, Vulkan headers, the loader and validation layers, ENet, zlib,
Zstandard and the pinned scalar Box2D 3.2.0 build with the
[per-point friction patch](box2d-friction.patch). Entering the shell installs
Git hooks. Use `make commit` for the Commitizen prompt.

For a build outside Nix, provide static archives and pkg-config metadata for the
application libraries and their dependencies. Build SDL3 with dynamic desktop
backends. Set `LUA_UTF8_LIB` and `LUA_LPEG_LIB` to the Lua module archives if
they are installed outside LuaJIT's module directory.

GitHub Actions runs `nix build --no-link --print-build-logs .#ci` on pull
requests and pushes to `master`. This build uses shared libraries from the Nix
binary cache and the pinned Box2D build. It runs `make test-fast`, which covers
the short unit tests, game catalogue checks and a ten-tick headless launch of
each demo.

Run `make fmt` to format sources and `make check` before committing. The full
check builds the viewer, checks formatting and spelling, runs linters and Git
hooks, and runs these tests without a physical display or GPU.

- `make test-unit` covers Lua settings, callbacks, logging, PNG loading, texture
  management, frame bytes, material movement and reactions, tile seams,
  movement, digging, oil chains, input ordering and replay. Map tests cover
  queue overflow, large batches, prefetching, slow arrivals, blocked seams, prop
  spawning, collision recovery and restoring pending loads. Frontier tests cover
  signed coordinates, edits across splits, returning to an evicted chunk and
  replay through a split and reunion. Stream tests compare live materials,
  textures, collision and picking masks, avatars, kicks and grips against the
  host. They cover the five-player gate release, beam fracture, prop tools,
  vertical flight, the cistern trip, eviction, prediction, skipped views and
  malformed updates. Local checkpoint tests cover sleeping, held and burning
  props. The solver tests compare 5,000 ticks after restoring a sleeping stack
  and a breaking beam.
- `make test-catalogue` checks lookup priority, manifests and launching a game
  by name or path.
- `make test-demos` launches an isolated copy of each demo headlessly.
- `make test-network` checks spectators, reconnects, late joins during a burn, a
  stalled viewer, bounded queues and final view delivery. It tests grab retries
  during delayed confirmation and checks packet encoding across long stretches
  of unchanged pixels. It also checks texture delivery by area, push and pull
  priorities, limits on outstanding batches and bytes, malformed requests, and a
  barrel whose image arrives after placement. It replaces a wall image while the
  transfer window is full and checks that a distant player receives none of that
  wall's images. A crowded join checks that live art and the Spray stencil
  arrive ahead of prefetches. One viewer stalls while another cycles through 30
  scenes of 2,000 textures each. Both end with the last scene's images. It runs
  four clients over [simulated Wi-Fi](#simulate-wi-fi) and checks each player's
  actions against a headless replay of the host recording.
- `make test-regions` streams a five-player split and reunion with a delayed
  cold load on the host.
- `make test-window` checks the launcher, seed and connection fields, repeated
  world launches, admission, spectator controls and team changes. It also checks
  explicit local sharing, toolbar edits, floating, flight, digging, a two-size
  rock tool, edits after scrolling and resizing, edits at shutdown, demo
  controls and read-only playback under Xvfb with Lavapipe and Vulkan
  validation. It also checks a peer using Paint and Spray on a barrel and rock,
  pouring blood, planting a fir, placing a box, blocked placements, a third
  player joining and editing after placement, lifting a beam and placing a boat.
  It pauses a host to check the local rock preview and the Bomb outline before
  and after image delivery. A three-player game with no toolbar tests
  Lua-defined shortcuts, mouse and keyboard targeting, and team, personal and
  hidden cursors. It also checks chat focus, selection, formatting and clipboard
  editing, the message monitor, drawing and undo, the HUD controls, blocked
  placements and paint previews. Inspect screenshots and logs in `build/`,
  including `room.png`, `join.png`, `resized.png`, `portrait.png`,
  `portrait-metrics.png`, `wide.png`, `column-large.png`, `column-small.png`,
  `column-placed.png`, `blocked.png`, `barrel.png`, `spray.png`, `paint.png`,
  `blood-brush.png`, `join-fir.png`, `join-box.png`, `background.png`,
  `background-water.png`, `background-grab.png`, `background-lift.png`,
  `grab-ready.png`, `grab.png`, `boat-preview.png`, `preview-pending.png`,
  `preview-delivered.png`, `burning.png`, `quenched.png` and
  `replay-window.log`.
- `make test-probe` compares the standalone
  [replication probe](docs/pixelfall-probe.c) with its expected digests.

The binary codec tests in `make test-unit` classify all one- and two-byte
inputs, check number and length boundaries and run 512 randomized cases. Each
case generates a Lua value, checks its round trip and tests truncated, extended,
modified and random bytes. The Lua decoder, wire validator and replica reader
must agree. With the one-byte test topic, the message reader also participates
for payloads up to 8,188 bytes. Every accepted value must encode back to the
same bytes.

Run `make fuzz-codec` for 50,000 cases with AddressSanitizer and
UndefinedBehaviorSanitizer. Each case has its own seed. To repeat one case, use
the seed printed on a failed check, for example
`make fuzz-codec FUZZ_SEED=8123 FUZZ_CASES=1`. Increase `FUZZ_CASES` to run
consecutive seeds starting there.

For a quick refactoring check, run `make build/test-regression` and
`./build/test-regression`. The five-player trace compares each delayed view with
a fresh draw from a full simulation scan. It checks all 32 ticks against fixed
world digests in `tests/regression.c`. Investigate the first differing tick and
field before updating those values for an intentional rules change.

Run `make bench-map` to measure generation of cold batches in the default and
Depths demos. It excludes grid installation and simulation.

Run `make coverage` for GCC line and branch coverage of the CPU modules and
camera motion. It runs the unit suite with separate binaries, resets counters on
each run and writes annotated sources to `build/coverage/*.gcov`. The report
excludes the viewer, network transport and standalone probe.

For longer checks run `make test-replay` (10,000 ticks replayed twice) and
`make bench-room` (tile skipping versus full scans and full-map compression).
The five-player trace reports how many ticks searched for terrain support, the
total cells visited and the peak visits in one tick.

The room benchmark also times 96 diamond-shaped props falling onto rock ridges,
boxes falling onto sand dunes and rounded hills. Each scene edits 32 tiles every
tick. It reports the initial polygon count, total CPU time and time spent
rebuilding colliders and stepping Box2D. It then drops 49 and 192 wooden boxes
into water and oil and reports how many ticks exceed the 60 Hz budget.

### Game scene benchmarks

Run `make bench-scenes` for all eleven scripted scenes or use an individual
target. Each uses seed 57017 and measures the normal host tick headlessly, as
fast as the machine can advance. To compare thread counts for the same scene,
run the following commands. Omit the scene directory to time all eleven.

```sh
make build/scenes
build/scenes --workers 1 experiments/falling_props
build/scenes --workers 5 experiments/falling_props
```

- `make bench-falling-props` runs 480 ticks. A stationary player makes radius-32
  cuts through a cave with vines, mushrooms, sand-bottomed ponds, and a coal
  pocket above lava.
- `make bench-floodworks` runs 540 ticks. A harbor operator opens three sluices
  in stages. Water and oil descend through a terraced channel into a dock with
  boats and floating cargo.
- `make bench-sawmill-fire` runs 540 ticks. Fires spread across three connected
  timber mills, breaking supports and dropping floors and lumber. The operator
  opens a firefighting cistern while the mills burn.
- `make bench-survey-expedition` runs 600 ticks. Three players start at a depot.
  Two scouts use travel gates to reach cold terrain, fly in opposite directions,
  return, then revisit their sites. Two peer views are encoded every other tick.
- `make bench-quarry-blasts` runs 540 ticks. Six pairs of charges open terraced
  ore benches. The blasts fracture terrain, bend steel chutes and launch shards
  and gravel through the lower workings.
- `make bench-freight-yard` runs 510 ticks. Five players haul and release loaded
  trolleys across icy loading bays. Brittle jugs break under impacts and spill
  their contents across the route.
- `make bench-castle-siege` runs 540 ticks. Five archers trade volleys across a
  moat. Regular and burning shots hit barricades and players while the scripts
  score hits, respawn players and resupply the defenses.
- `make bench-foundry` runs 540 ticks. Three lava-heated furnaces melt steel
  grates and moving molds before successive releases from quench tanks send
  water through the hot metal.
- `make bench-salvage-docks` runs 540 ticks. Three divers work among floating
  punts as repeated drops send sealed, dye-filled casks through oil and water.
  Crews cut open submerged casks while the winches are still moving the punts.
- `make bench-timber-slide` runs 540 ticks. Paired rockfall dams release scree
  through three stands of rooted firs. The operator then cuts the trunks in
  passes so the falling crowns collide with the loose scree.
- `make bench-storm-response` runs 540 ticks. Five players clear flood gates and
  deploy booms at separate outposts. Four crews return to the depot, then
  revisit the flooded sites and resume work with their original booms and
  terrain edits.

The reports give elapsed tick percentiles, ticks over the 60 Hz budget, terrain
work, loose prop counts, matter transfers, and collider and solver time. A prop
counts as falling when it moves downward faster than 0.5 m/s. The cave reports
cut ticks, the quarry reports detonation ticks, and the timber slide reports
felling ticks. The freight yard counts active drags, slippery footing and oil
coating in player-ticks. The siege counts shot inputs and damage events. The
foundry samples molten steel, steam and lost mold pixels. Salvage counts loaded
casks below the waterline, breached shells and swimmer-ticks. The timber slide
checks for scree inside rooted tree masks and counts detached crowns.

The expedition, freight yard, siege, salvage docks and storm response publish
snapshots during the host tick. Every other tick the harness encodes each peer's
world view with the network encoder. `Peer views` reports that cost, and
`Tick + views` adds it to the host time for those ticks. Byte counts cover
encoded world views. Grid timings cover ticks that move a player grid, increase
the grid count or bring all players back to one grid. A busy split tick has a
separate grid for every player with at least 64 changed terrain cells in each.
All scenes run without network sockets or GPU rendering. Setup and the final
primary-grid digest are outside the timed ticks. Compare runs with the same
build flags on the same machine.

After `make build`, watch a scene with
`build/pixelfall run ./experiments/floodworks --solo --ticks 540`. Use the
matching script directory and tick count to watch the other scenes. In the solo
expedition the camera follows the west scout's route. Run the benchmark targets
for the full multiplayer workloads.

### Other performance tools

`make bench-textures` measures five-player brush strokes and 320 barrels at
rest, sprayed, leaking or removed. It also cycles through every barrel size,
checking that each batch releases its paint storage after removal. It compares
each restored view with the host and reports tick time, live prop paint bytes
and checkpoint sizes. A final scene times five simultaneous explosion flashes
and hashes the visible art. It then measures creating and releasing 100,000
anonymous image and prop pairs in Lua and checks that the shared catalog stays
the same size.

`make bench-canvas` measures CPU time and pixel throughput for 256 × 256 Lua
canvas operations, including gradients, alpha composition, layered noise, blur
at two radii, ordered dithering and indexed export. It excludes rendering and
GPU uploads.

`make bench-queries` times Lua calls in a single host tick. It measures an 8 ×
256 terrain read, copying and counting water in a 64 × 128 tank, listing all 24
props and selecting three by damage group. It also times idle, movement and fill
input assignments using the same sample tables for every iteration.

`make bench-codec` reports payload bytes and CPU time for Lua encoding, batch
validation and decoding. It times a message from encoding through receipt, a
single-topic snapshot from assignment through a peer read and the cost of
collecting an encoded host batch for one peer. These tests exclude callbacks,
compression and network I/O.

`make bench-topics` measures Lua reads and writes in host callbacks. With 4,096
extra topics, it times one assignment per tick and reports the cost of encoding
one changed topic per view, with and without updating the peer's baseline. It
also times staging and releasing the corresponding client update. The benchmark
skips physics and transport.

`make bench-timers` compares C scheduling costs for a timing wheel and deadline
heap without executing Lua callbacks.

`make bench-assets` sends 2,000 textures per scene to four loopback viewers. It
reports combined CPU time and application bytes in both directions for host
pushes and client pulls, then checks the pixels, names and retirements. The
masked push uses images with roughly half their pixels transparent. See the
[texture measurements](docs/pixelfall-architecture.md#texture-delivery).
`make probe` and `make bench` run the separate synthetic experiments.

See the [engineering practices](CONTRIBUTING.md), the
[architecture and measurements](docs/pixelfall-architecture.md) and the
[implementation plan](docs/pixelfall-plan.md).

### Simulate Wi-Fi

`make test-network` runs on one machine without special privileges. Each client
uses a separate loopback UDP relay. Three links model 5, 10 and 20 ms base round
trips with 0%, 0.1% and 1% loss respectively. The fourth uses 20 ms and 2% loss
plus reordering, duplication, a six-packet burst loss and a 250 ms outage during
a cut. All links add up to 5 ms of jitter each way. See
`build/network/*-link.log` for packet counts and `build/network/wifi.pfr` for
the recording.

To try your own settings, start a host with `--direct --host 24680` and run the
following in another terminal.

```sh
make build/relay
build/relay 24680 20 5 10
```

The arguments are the host port, base round trip in milliseconds, maximum added
one-way jitter in milliseconds and loss per thousand packets. Append `--disrupt`
for the fourth link's scripted faults. Join with
`build/pixelfall run ./demos/default --direct --join 127.0.0.1 PORT`, replacing
`PORT` with the port printed by the relay. Use one relay per client and press
Ctrl+C to stop it. Fixed seeds repeat the impairment choices by packet number.
Timing and packet counts can vary between runs.

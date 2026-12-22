# Lua window and controls

## Design

A game can render the world with no interface, tools or avatar. The local Lua
state owns its window on hosts, joining clients and replay viewers. SDL supplies
events in order, including Escape, modifier state, focus transitions, button
releases outside the window and wheel deltas. Lua chooses when to quit, how to
hit test, which gestures survive leaving the world and which keys drive the
player. Export logical coordinates and the signed camera transform of the last
presented picture. Refresh the pointer when the camera or confirmed crop moves.

Use three clocks. Local events can enqueue discrete actions immediately.
Sample held controls once per outgoing input, including the optional headless
demo driver. Draw from the displayed snapshot or predicted local stream copy.
Only validated samples enter the existing numbered retry queue and deterministic
frame path. The host can inspect or replace them in gameplay callbacks.
A replay runs the presentation callbacks without enabling edits. Never attach
presentation callbacks as simulation scripts or include them in rule hashes.

Use SDL's existing text and shape primitives for a small immediate drawing API.
The demo already has pixel-sized graphics and needs no retained widget tree or
new UI dependency. Lua reserves viewport margins and draws all bars, labels,
buttons, metrics, markers, connection and spectator screens. Give it the
displayed poses, nearby inputs, grips, pending samples and counters. Lua draws
any number of cursors, at mouse or scripted positions, filtering by the local
slot and game state. Team membership stays in Lua. A game needing confidentiality
can hide shared targets and distribute positions in targeted host messages.

Keep the expensive world pixel passes in C. Lua requests pixel previews before
upload and draws overlays afterwards. Expose placement bounds and mask outlines,
paint, material tint, pickable edges and the existing minimap as rendering
operations. Lua determines placement, visibility, styling, and input occlusion.

Replace palette bindings with individual numbered prop definitions. Only
dimensions, anchor, layer permissions and mask IDs need replication. Lua maps
sizes and shortcuts to IDs. Player operations describe simulation effects
including material deposition, placement, movement, grabs and projectiles.
Add a host cut command for disks through materials and props without a player.
Retain the existing host spawn, force, movement and query capabilities.

## Implementation and checks

1. Separate frame operations and prop IDs from UI metadata. Update protocol,
   validation, replay rules, fixtures and the shared Lua input codec.
2. Add protected local event and sample dispatch, queue integration and
   configurable margins. Exercise invalid input, missing callbacks, taps,
   read-only mode, and a game without tools.
3. Export the displayed frame and drawing primitives. Move the demo's input,
   tool definitions, automatic driver and interface into Lua. Exercise focus,
   resize, pointer capture, queued exits, visibility and manual cursors.
4. Document the API and responsibilities. Run CPU, replay, network, window and
   repository checks, inspect host and peer screenshots, then review the result
   against the design and correct regressions.

## Design review before implementation

- A callback tied only to confirmed views would lose fast strokes and freeze
  local controls during a stall. Dispatch every SDL event, allow several taps
  before one sample and flush the last stroke on shutdown. Keep the existing
  client view controller and its acknowledgment timing.
- A queued placement needs the exact definition chosen at press time. Use a
  single ID in the frame operation byte and leave radius independent. Validate
  both the published ID and layer at the host. Bump the network protocol for
  the smaller manifest and keep the invalid byte 255 reserved.
- Do not project events from a requested resize before the matching stream
  arrives. Clip overlays to a Lua-selected rectangle, and keep signed world
  math wide until checking bounds. Distinguish connecting, read-only and
  editable states even when the local slot is zero.
- Limit borrowed draw data to a protected call. Saved rendering functions
  must fail safely outside the appropriate phase. Do not let missing handlers
  imply a sample, a palette, a cursor or an Escape binding.
- Compare the demo with the existing pixel and action-count tests. Adapt the
  separate custom window fixture to define its own behavior and test a second
  game with independent key and cursor policies.

## Implementation review

The demo defines [controls](../demos/default/controls.lua), [placements and other
actions](../demos/default/tools.lua), [toolbar layout](../demos/default/palette.lua),
[cursors and previews](../demos/default/cursors.lua) and [the window
overlay](../demos/default/hud.lua). The engine has no tool list, palette positions,
shortcuts or team rules. It still owns the fixed-step effects of an input,
the world and avatar rendering, pixel operations requested by Lua and the
minimap raster. The [Lua API](../LUA.md#local-controls-and-drawing) documents
which calls are local and which require a host gameplay callback.

Review findings and changes

- A client could accept a click while the connecting screen was still visible.
  Window events stay read-only until the first world frame. The cursor fixture
  checks that every editable event uses the last drawn camera and crop.
- Losing the pointer during a grab left a sentinel position that a key press
  could turn into a drag toward the corner. The demo keeps the last world
  target for both the grab and its guide line until captured motion or release.
- Reading predicted controls over a confirmed target could show the wrong
  visibility or placement layer. The drawing table now uses the confirmed
  input. The local avatar uses predicted movement and Lua receives pending
  samples separately. The three-player window fixture compares the displayed
  input with its last confirmed view.
- The minimap changed SDL clipping for its viewport brackets and markers.
  Intersect those brackets with the caller's clip and restore it before
  drawing markers. The window test draws a clipped map over a black canvas
  and checks the whole panel area for stray pixels.
- The F3 panel could obscure the pointer while clicks and cuts still reached
  the world. The HUD now computes overlay bounds before previewing a tool.
  Drawing, clicks and brush resizing use those bounds, including after a resize.
  Scrolling over the header or minimap also leaves the brush size alone.
- A retried placement could appear in Lua as an idle sample with an active
  tap and background flag. Prediction now clears both when consuming the
  action. Placement previews enforce the same layer permissions as presses.
- Prediction replaced targets outside the current grid with a placeholder.
  Keep pending targets in signed world coordinates through camera and grid
  changes. The demo skips offscreen brush effects before calling the drawing
  API. The cursor fixture checks that a sender can still see its pending
  private target while the confirmed stream omits both coordinates.
- The two placement size functions shared a callback guard. They now check
  their own drawing phase, including when Lua retains a function across frames.
- Replay could deliver a syntactically valid placement to Lua before checking
  its definition and layer. Replay now applies the same checks as live input.
  The gameplay fixture tries an unbound ID and a forbidden background override,
  checks that no callback ran, then replays the original frame.
- An exit request in the same event as `game.send_host` could close the
  connection with the message still queued. Normal exit now gives local
  messages the same 2.5-second window as presses. In a loopback test the
  client queued three keys while the host was stopped and quit on the third.
  On resuming, the host received all three keys in order. Replay matched.
- In Grove the size of a long placement label crowded the damage counter.
  Keep the counter aligned while moving the label. The placement source and
  alternate now refer to the definition independently of its label and index.
- The compact placement manifest travels with the initial view. Simulation
  rules cover IDs and physical definitions. An unnecessary physics revision bump
  changed the tick-one digest even with identical behavior. Keeping the
  physics revision fixed restored the full regression trace. The reference
  digests are unchanged.

Verification

- The [local callback tests](../tests/game_local.c) round-trip all player
  operations and placement IDs through Lua at both signed coordinate limits.
  They cover missing callbacks, read-only access, invalid samples, layer
  permissions, queue overflow, focus loss and cuts without a player.
- The [three-player fixture](../tests/ui/init.lua) has no tools. Escape sends
  a request directly from the client key handler. The host's reply selects
  teammates, P selects personal visibility and H hides cursors. An arrow key
  controls the target manually and clicking switches it to the mouse. Z sends
  a final message and quits in the same callback. The test checks the host
  receives it exactly once before disconnect. Team filtering here is visual.
- A separate 120-tick loopback check set `hide_cursor` in the host sample.
  Both clients saw the target omitted from the shared view. The host read
  its sample in `game.on_tick` and sent the target through `game.send_client`
  to a teammate. Only that client received it. Replay matched the host.
- A separate bare window ignored Escape, F and clicking for 180 ticks.
  The water example in the reference and the Grove sapling each recorded a
  single click. Headless replay matched all three recordings. A 60-tick
  `make run` smoke test also completed.
- The frame and local callback tests passed with AddressSanitizer and
  UndefinedBehaviorSanitizer. With simulated Wi-Fi loss the Lua driver
  delivered two cuts per player and the 240-tick recording matched replay.
  The five-player region test reached tick 1,092. Window checks use Xvfb and
  Lavapipe. Physical LAN and GPU testing remains open.
- `make -j4 check` passed, including the Vulkan window tests, all three
  reference probe digests and repository hooks. Inspected the host, joining
  client and Grove screenshots.

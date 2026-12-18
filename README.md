# pixelfall

Explore a shared 3,200 × 1,152 world through a 640 × 384 window. Head east from
the starting tank, cross the lake and sand quarry, then follow the marsh walkway
to the cistern. Cut the wooden plug under the cistern to flood the dunes.

Press **F** and fly up with **W** to find two floating islands, one above the
right-hand starting tank and one above the marsh. The catch basins, lake and
marsh reach almost to the bottom of the world. Hold **S** to dive, or fly down
the dry shaft between the last two dunes at the eastern edge.

Play alone or with up to four friends on a trusted LAN. By default every machine
keeps the full map, simulates the same active areas at 60 ticks per second and
checks each tick against the host. The experimental
[streaming mode](#stream-a-local-view) keeps only nearby tiles on remote
clients.

## Run

On x86-64 or AArch64 Linux with Nix flakes enabled, run the following from the
repository root.

```sh
nix develop
make help
make run
```

Run `make run` again in another terminal to join the same world. The first
window hosts on `127.0.0.1:24680`. Up to four more windows can join. Closing the
host ends the session for everyone. Set `PIXELFALL_PORT` in each terminal to use
a different local port.

Automatic sharing applies only when you pass no arguments. Use
`make run ARGS="--solo"` for an independent room. You can combine `--solo` with
options such as `--record` and `--demo`. Run `build/pixelfall --help` for all
options.

Pass Pixelfall options through `ARGS`. For example,
`make run ARGS="--host 24680"` starts a host and
`make run ARGS="--headless --demo --ticks 120"` runs a short simulation without
a window.

The arrow marks your player. You start on the wooden gate and float up to the
surface. Use **A** and **D** to move, **W** to jump from land or water, and
**E** to dig under your feet. Hold **S** to dive back to the gate. Release it to
float up again. You can walk up and down sand slopes and tilted props one cell
at a time.

To travel east, jump out of the starting tank onto its right rim. Jump across
the stone ledge to the next tank and follow the descending steps to the bridge.
On the way back, jump from the bridge onto the lowest step and work your way up.
Jump from the left edge of the highest step into the water.

Your camera eases toward your character's center on both axes, including at the
world edges. The minimap in the upper right shows each player as a dot in their
suit color. Nearby dots spread apart slightly so you can see everyone. Matching
outlines show the part of the world each player can see. Yours follows your
camera and appears on top. Other outlines are centered on the players' shared
positions. Teal tiles are active and dark blue tiles are sleeping. Press **M**
to hide or show the minimap. The strip under the top bar shows your horizontal
view in pale blue.

Each player keeps a 640 × 384 area active with a 128-cell margin on all four
sides, rounded out to whole 64 × 64 tiles. Overlapping areas share one
simulation. After the last player leaves a tile, it runs for two more seconds.
Water, fire, particles and props then pause until someone returns. Queued
physical edits can wake their targets. Paint and Spray only change color. Moving
props keep enough space active to finish each step.

Use **A** or **D** to face left or right. Your player keeps facing that way when
you stop. Press **Q** to kick from your feet in the direction you face. A close
kick hurts another player or chips one pixel off a prop on either layer. A kick
sends a default-size box flying with a small spin. You can also scatter a little
sand from a nearby pile or splash the surface of water or oil.

Press **F** to toggle free flight. Use **WASD** to fly and release the keys to
hover, even underwater. Rock, wood, sand and the room edges still block
movement.

**DMG** tracks damage up to 65,535. A kick from another player, a hard landing
or a hit from a fast foreground prop adds one point. A normal jump on level
ground is safe. Falling more than 34 cells from rest onto dry ground hurts.
Water cushions the landing if you're at least three cells deep. Kicks and hard
impacts chip props at the point of contact and can split them apart.

Fire and embers turn your player orange and add one point per tick in either
movement mode. Each point of damage sprays a drop of blood. Blood flows and puts
out fires like water. Red blood particles and blue water particles gradually mix
by swapping places with their neighbors. Blood leaves red stains on rock, wood
and foreground props. Stains move with props when you throw or cut them.

Click a tool on the toolbar. Use its **\<** and **>** arrows or scroll over it
to browse more tools. Press **Tab** or **Shift+Tab** to select the next or
previous tool across pages. **1** through **9** select the numbered tools from
any page. For brushes, use **1** sand, **2** water, **3** rock, **4** wood,
**5** fire or **6** oil. Select **BLOOD** on the second toolbar page to pour
blood. Oil floats on water. Pour more water on top and it sinks through the oil,
then spreads beneath it. Light the oil with fire to start a chain reaction. Each
blast can ignite nearby oil for the next tick. Hold the left button to paint,
the right to erase. Scroll over the room to resize the brush. **Space** cuts a
circle of radius 16 when the cursor is in the room. Try it at each end of the
wooden gate under the center tank. **Esc** quits. Run
`build/pixelfall --hourglass` for the original demo.

The viewer needs a Wayland or X11 session and a Vulkan driver. Use
`vulkaninfo --summary` to inspect devices. For software rendering in the shell,
run `VK_DRIVER_FILES="$LAVAPIPE_ICD" make run`.

## Paint rock, wood and props

Use **4** to build with wood. Like rock, it stays where you put it, even
underwater or without support. Cut both ends of the gate and the middle stays in
place. Wood catches fire, including the roof, windows and door of the house.
Burning or erasing wood also removes its paint.

To draw freehand, select **PAINT** on the second toolbar page. Hold the left
button and drag to paint turquoise on rock, wood or props. Scroll over the room
to resize the round brush. Moving onto the toolbar ends the stroke.

Select **SPRAY** and left-click to stamp a neon heart. The preview shows where
the ink will stick. The stamp is always 13 × 11 pixels and clips to rock, wood
and visible props, even across their edges.

Both tools change only the surface color. You can paint through water, but oil
and flames block the ink. The paint moves with each piece when you cut or throw
a prop. Right-click still erases the material underneath.

## Spawn and throw props

**7** selects wooden beams, and **9** selects a wooden boat with a flat floor
and short sides. The second toolbar page has **BOX** and **BARREL**. A barrel is
wood all the way through, including its painted metal hoops. Each barrel holds a
random supply of water, oil or blood. Try nicking a side with a small eraser to
see what drips out. Widen the hole for a faster stream. If you split a barrel,
the pieces share what's left and leak from their own cut edges. Erasing a whole
piece removes its contents too.

These props share the physics of the starting beam in `--beam`. Wooden props
float in water and sink through oil. Props rest on settled sand, even after a
hard throw. Dig away their support and they fall with the pile. A burning prop
can light oil or painted wood on contact. Water cools the touching part of the
prop before the fire can spread.

1. Select **BEAM**, **BOX**, **BOAT** or **BARREL**. You can also hold **Shift**
   with the beam selected to place a box. Scroll over the room to resize the
   outline and left-click to place the prop. A red outline means the prop won't
   fit. Inside the room, stripes show which cells are in the way.
1. Hold **Ctrl** as you left-click to place a dimmer background prop. It falls
   through water, oil, players and all other props. It still rests on solid
   walls and sand, and catches falling sand. You can see and grab it through
   water. Oil hides it. Combine **Ctrl** and **Shift** to place a background box
   with the beam tool.
1. Select **8** to outline available props in your player color. When the status
   bar reads **READY**, hold the **left button** to grab. You can also hold the
   **middle mouse button** with any tool. Grab near the center to lift a prop or
   near an end to swing it.
1. Drag and release while moving to throw. Hold still first for a gentle drop.
   Try cutting a beam with **Space** and throwing the pieces separately.

## Plant and cut firs

Select **FIR** on the second toolbar page. Scroll to resize the tree, then
left-click where you want the base of the trunk. Firs always grow upward in the
background. You can walk through them, paint them or set them on fire.

For a clean cut, scroll down to a small brush and **right-drag** across the bare
trunk. Any wood still connected to the original bottom row stays fixed, even if
you dig away the ground. The severed top falls as a separate background prop.
Grab it with the **middle mouse button** to swing or throw it.

## Share the room

Build with `make build` on each machine using the same revision. The host runs

```sh
build/pixelfall --host 24680 --record build/game.pfr
```

Each friend runs the following with the host's IPv4 address. Use 127.0.0.1 for a
second window on the same computer. The chosen UDP port must be reachable. The
protocol has no authentication or encryption.

```sh
build/pixelfall --join 192.168.1.20 24680
```

You can join or reconnect after someone places a prop. The host sends a
compressed snapshot of the current room, including the physics solver. Only join
a trusted host using the same build. If the snapshot exceeds 16 MiB before
compression, the host declines the join and keeps the game running. The host
keeps ten seconds of commands for packet repair. Only `--record` saves a full
replay.

**F3** shows the latest host tick, verified tick and hash, displayed tick,
active cell count, step time, round trip time, estimated missed deadlines and
outgoing application bytes per second. The panel shows the displayed view's
world coordinates and tile counts. Compare hashes at the same verified tick. The
cursor moves immediately. The room trails by two ticks and holds during a gap.

If a peer's simulation disagrees with the host or falls more than ten seconds
behind, it holds the last verified view and requests a fresh checkpoint.
**RESYNCING...** appears while that peer restores and catches up. The host and
other players can keep playing. Once controls return, press again to resume a
brush stroke or drag. Restart the client after a disconnect or if recovery stops
after three attempts.

## Stream a local view

Use `--stream` on **both** sides to try a smaller client. Start the host with

```sh
build/pixelfall --host 24680 --stream --record build/game.pfr
```

Then join from another terminal or computer with the host's IPv4 address.

```sh
build/pixelfall --join 127.0.0.1 24680 --stream
```

The host runs the usual physics and can replay its recording without `--stream`.
A client downloads the area around its player, including two live tiles beyond
the view on each side. One more ring of tiles waits in the cache. Travel to load
new terrain and evict distant tiles. The minimap shows live and cached tiles and
nearby players. **F3** shows incoming view bytes per second and the number of
unconfirmed input samples.

Movement, jumps and kicks respond locally for up to eight samples. During a
short stall the preview holds there. After a second it falls back to the last
confirmed pose. Pending brush strokes and cuts have a temporary tint. The host
confirms edits, collisions, damage and moving props. A prediction can change
when the next update arrives. The host normally sends 30 views per second and
can skip views on a slow connection. A busy pool can use more bandwidth than the
default command protocol. Run `make bench-stream` to compare both on the
[same beam trace](docs/pixelfall-architecture.md#streaming-a-local-view).

Use this mode for interactive rooms, including `--beam` on the host. The
scripted `--beam-test` and `--regions` runs still use full replicas. The host
still stores the fixed map. Procedural generation is future work.

## Break a burning beam

Run `make run ARGS="--solo --beam"` to start with a beam. Adding `--demo` turns
on the automatic brush and keeps your controls active. A wooden beam rests on
two short rock supports above the full tank on the right. Ignite the wood with
**5**, cut through its middle with **Space** and erase the supports. Watch the
pieces turn as they fall, splash and float back up. The center gate and hearth
still work.

Use `make run ARGS="--solo --beam-test"` to watch the read-only two-player
script. It supplies both players' inputs and cannot be combined with `--demo`.

For the 30-minute agreement test, use the same build on both machines. Run the
host first. It waits for the first peer at tick zero. Later peers load a
snapshot at the current tick.

```sh
build/pixelfall --host 24680 --beam-test --ticks 108000 --record build/beam.pfr
```

On the peer, substitute the host's IPv4 address. Use `127.0.0.1` on one
computer.

```sh
build/pixelfall --join 192.168.1.20 24680 --beam-test
```

The host runs both scripted players even if a viewer leaves. For interactive
play, use `--beam` on both sides. The host enables controls when the first peer
joins. Add `--headless` on either side to skip rendering.

Compare `tick=108000`, `digest`, the rolling `beam trace` over all ticks and the
transfer counts. The trace and counts cover only locally simulated ticks. After
a late join or checkpoint repair, compare the final tick and digest with the
host. The collider and solver times are separate totals in milliseconds and will
vary by machine. A digest mismatch or automatic checkpoint repair during the
agreement test counts as a failure even if the final digests match.

Replay the capture with `build/pixelfall --headless --replay build/beam.pfr`.
The recording selects the scene. See the
[beam trace](docs/pixelfall-architecture.md#beam-trace) for expected events and
the local restore test.

## Split and reunite five players

Normal play already activates terrain around players. The `--regions` option
runs a separate scripted test with distant rooms and page loading.

Run `make run ARGS="--regions travel --ticks 1092"` to watch the five-player
trace. Five scripted players split into groups of two and three, spread out to
five rooms, leave fires behind and return. The camera follows one slot. The
bottom bar shows the union of the players' footprints and the number of frozen
pages. Press **F3** for timing and agreement metrics.

`make bench-regions` compares 840 ticks in one shared room and five separate
rooms, then runs the split trace with a host and four independent peers on
loopback. `make test-regions` runs the travel trace with one peer delayed by 100
ms on its first cold load. Check `build/regions-split/` and
`build/regions-travel/` for individual logs. Each process reports tick costs in
microseconds and the time spent advancing abandoned rooms during grace.

To measure the target CPUs, start a host and run the second command on each of
four peers with the host's address. Use the same build and route on all five.
Omit `--headless` to watch each local view.

```sh
build/pixelfall --host 24680 --headless --regions split --ticks 840
build/pixelfall --join 192.168.1.20 24680 --headless --regions split
```

The host waits for all four peers. Compare the final tick and digest, then check
p99 on the slowest machine against 12 ms. Repeat with `travel` and 1,092 ticks
on the host. Add `--delay-load` on one travel peer to exercise the load stall.
These are read-only traces. They start at tick zero and do not support late
joins or room recording. See the
[measurements and scope](docs/pixelfall-architecture.md#five-player-trace).

## Record and replay

`--record FILE` is optional in solo and host modes. Press **Esc** to finish
writing. Pixelfall waits up to 2.5 seconds for confirmation of pending edits,
jumps and flight toggles. Press **Esc** again to skip the wait. The terminal
reports any unconfirmed edits.

Use the same build for all players and for replay. The game uses rules revision
**44**. Recordings from earlier revisions will not load. Recording version 2
selects the ordinary room and version 3 selects the beam. Playback is read-only.
The camera follows the first active player, including in games recorded by a
headless host. **F3** toggles the metrics and **Esc** exits. Replay stops at the
first mismatch. Add `--headless` to check a replay at full speed without a
display.

```sh
build/pixelfall --replay build/game.pfr
build/pixelfall --headless --replay build/game.pfr
```

For automatic painting, add `--demo` to any player. The **AUTO** cursor shows
the scripted brush. It cuts the gate at the start and every three seconds. Hold
a mouse button to take over until you release it. The demo resumes without
repeating missed cuts from earlier intervals. Without `--demo`, a headless
client watches without sending brush input.

`--ticks N` stops at world tick N. A client joining after that tick reports an
error. A headless solo run requires a tick limit. A headless host runs at 60 Hz.
Add `--loss-test` to the host to suppress isolated and burst frame sends.

## Development

Outside the shell, `nix build` produces `result/bin/pixelfall` and `nix run`
launches it. For direnv, put `use flake` in a local `.envrc` and run
`direnv allow`. The shell supplies GCC, SDL3, Vulkan headers, the loader and
validation layers, glslang, SPIR-V tools, ENet, Zstandard and the pinned scalar
Box2D 3.2.0 build. Entering it installs Git hooks. Use `make commit` for the
Commitizen prompt.

Run `make fmt` to format sources and `make check` before committing. The full
check builds the viewer, checks formatting and spelling, runs linters and Git
hooks, and runs these tests without a physical display or GPU.

- `make test-unit` covers frame bytes, material movement and reactions, tile
  seams, movement, digging, oil chains, input ordering, history, replay and the
  hourglass. A player walks and jumps to the far edge, opens the cistern and
  returns to the starting tank without taking damage. The test checks a late
  join and a replay of the round trip. Activity tests cover overlapping views,
  frozen props, water at a paused edge, delayed paint strokes, a row of rooted
  trees and a late join during the countdown. The suite prints the gate trace
  and compares all five players on the host, peer and replay for 250 ticks. It
  checks the beam trace for 360 ticks and compares 5,000 ticks after restoring a
  sleeping stack and a breaking beam. The checkpoint tests restore held,
  sleeping and burning props in a separate world and reject incomplete or
  inconsistent snapshots. A simulated link drops, reorders and duplicates live
  batches during a five-player test with 100 props, paint and blood. After
  repair the test checks the colors and hit masks against a full redraw.
- The stream tests check eviction, stale cached tiles becoming live, skipped
  updates during a fracture, movement prediction and rejection of incomplete
  views. Network tests run a stream host with a delayed, lossy client and verify
  the host recording. The window test pauses a stream host to check that a local
  rock preview appears before the confirmed edit.
- `make test-network` checks spectator recordings and recovery from missing
  frames. A late peer joins after the first 600 ticks expire from the repair
  buffer and verifies the final state over a delayed, lossy connection. The
  recovery test corrupts a prop and the grid, stalls a connected peer beyond
  history and checks recovery after a bad checkpoint. The suite also runs four
  clients over [simulated Wi-Fi](#simulate-wi-fi) and checks their edits and
  final digests against a headless replay.
- `make test-window` checks the hourglass, automatic local sharing, toolbar
  edits, floating, flight, digging, edits after scrolling and resizing, edits at
  shutdown, demo controls and read-only playback under Xvfb with Lavapipe and
  Vulkan validation. It also checks a peer using Paint and Spray on a barrel and
  rock, pouring blood, planting a fir, placing a box, blocked placements, a
  third player joining and editing after placement, lifting a beam and placing a
  boat. Inspect screenshots and logs in `build/`, including `room.png`,
  `join.png`, `blocked.png`, `barrel.png`, `spray.png`, `paint.png`,
  `blood-brush.png`, `join-fir.png`, `join-box.png`, `background.png`,
  `background-water.png`, `background-grab.png`, `background-lift.png`,
  `grab-ready.png`, `grab.png`, `boat-preview.png` and `replay-window.log`.
- `make test-probe` compares the standalone
  [replication probe](docs/pixelfall-probe.c) with its expected digests.

For longer checks run `make test-replay` (10,000 ticks replayed twice) and
`make bench-room` (tile skipping versus full scans and commands versus
compressed state). The room benchmark also drops 49 and 192 wooden boxes into
water and oil and reports how many ticks exceed the 60 Hz budget.
`make bench-textures` measures five-player brush strokes and 320 barrels at
rest, sprayed, leaking or removed. It also cycles through every barrel size,
checking that each batch releases its texture memory after removal. It compares
each restored view with the host and reports tick time, live prop texture bytes
and checkpoint sizes. `make probe` and `make bench` run the separate synthetic
experiments.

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

To try your own settings, start a host on port 24680 and run the following in
another terminal.

```sh
make build/relay
build/relay 24680 20 5 10
```

The arguments are the host port, base round trip in milliseconds, maximum added
one-way jitter in milliseconds and loss per thousand packets. Append `--disrupt`
for the fourth link's scripted faults. Join with
`build/pixelfall --join 127.0.0.1 PORT`, replacing `PORT` with the port printed
by the relay. Use one relay per client and press Ctrl+C to stop it. Fixed seeds
repeat the impairment choices by packet number. Timing and packet counts can
vary between runs.

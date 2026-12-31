# Pixelfall architecture

Pixelfall runs one shared, destructible world for up to five players on a
trusted LAN. **The host simulates every active area at 60 Hz.** Each remote
player receives a [local view](#streaming-a-local-view) at up to 60 Hz. A
[recording](#recording-and-replay) preserves every tick, including ticks that no
viewer saw.

When a player cuts a burning beam, a fragment can fall outside the camera and
displace water. Pressure can travel through the connected pool and change the
waterline on screen in a single tick. A client simulating only visible commands
would miss those interactions. The host resolves them once, then crops the
result for each viewer.

The [README](../README.md) covers running and testing the game. The
[Lua API](../LUA.md) specifies script behavior. The
[implementation plan](pixelfall-plan.md) tracks physical Wi-Fi qualification and
persistent saves.

## Why stream views

The host can advance without waiting for late input and skip updates for a slow
viewer. Five separated players increase simulation work. Four viewers watching
the same collapse share one simulation area, but the host still encodes four
independent views.

| Alternative        | Cost for Pixelfall                                     |
| ------------------ | ------------------------------------------------------ |
| Input lockstep     | One lost packet can stall the whole group.             |
| Peer replay        | Every peer must run every active solver identically.   |
| World rollback     | Corrections can repeat expensive collapse ticks.       |
| Regional authority | Peers must reconcile shared pools and bodies at seams. |

The design draws on
[Noita's grid and rigid body interactions](https://www.youtube.com/watch?v=prXuyMCgbTc&t=354s),
[Entangled Worlds' spatial scheduling](https://github.com/IntQuant/noita_entangled_worlds/blob/b4f12cd0/quant.ew/files/system/world_sync/world_sync.lua),
[Factorio's server-selected inputs](https://factorio.com/blog/post/fff-147) and
[Signs of Danger's rollback experiments](https://www.slowrush.dev/news/rollback-performance/).
The [standalone probe](#replication-probe) isolates the bandwidth tradeoff. The
[beam](#beam-trace) and [five-player](#five-player-trace) traces exercise the
engine.

## Menu and lobby lifetime

Read the two independent opt-ins in `game.json` before opening a socket. Direct
games and explicit `--direct` runs load `init.lua` immediately. A menu game
starts with a window (unless headless), a menu Lua state and a small lobby
record. The default menu is Lua so games can reuse the controls or replace
the entire screen.

Direct launches from the catalogue and command line start independently.
Only explicit `--local` runs use a busy loopback port to select the client
role. A bound port alone provides no game or protocol information. A menu
lists compatible discovery results and waits for a join request.

The application owns the lobby across launches. A menu requests a start and the
application switches states after Lua returns. Only then does it run `init.lua`,
freeze assets and create a host world or a client stream cache. Returning tears
down that entire run, including input queues, timers, textures and script
references. Reusing a gameplay VM would require undoing frozen settings and
clearing arbitrary Lua globals. Instead, bounded binary values carry launch
options and local results across the boundary. The native window and ENet
connection can survive. A lost host sends the client back to a local menu.

### Lifecycle review

- Check both catalogue IDs and direct paths at the common launch boundary.
  A missing or malformed opt-in must never open a socket.
- Keep lobby events outside the simulation. Deliver changes and requests when
  they happen. Menu drawing needs no simulation clock. Keep gameplay policies
  such as team sizes, death and substitution in Lua.
- Detach presentation and transport borrowers before closing the VM. Reset
  camera history, input capture and per-peer replication baselines for each run.
- The recording header cannot reproduce arbitrary menu choices and out-of-tick
  policy events. Keep recordings and scripted benchmarks on the direct path.

### LAN discovery

[Discovery](../src/discovery.c) uses a separate nonblocking IPv4 UDP socket.
Each process binds the same wildcard port with `SO_REUSEADDR`. Linux can
accept a LAN broadcast for transmission without delivering a local copy.
Send requests and announcements to the configured destination and to
`127.255.255.255` so every local browser can hear them. When the source matches
the receiving interface's local address from Linux `IP_PKTINFO`, use
`127.0.0.1` for the listing. Winsock supplies the destination address instead,
so Windows checks the source against the machine's IPv4 address table. This
merges both copies without merging different machines that share a lobby name
and port.

An offline coop menu broadcasts an empty datagram on entry and every six
seconds. A listed host broadcasts on opening, every two seconds and on request,
coalescing requests to allow at most one reply per 250 ms. The same host
continues advertising through gameplay so late arrivals can request admission.

A beacon starts with `PFL1`, the little-endian 32-bit ENet lobby protocol and
16-bit game port, then one byte each for the game and lobby name lengths and
the two names in that order. The browser requires an exact protocol and game
name match. Remote addresses come from the datagram source. A beacon suggests
an endpoint and grants no membership. The normal ENet handshake still applies.

Each poll handles at most 32 packets. Keep up to 32 distinct address and port
pairs and ignore new pairs while full. Refreshes extend the six-second expiry
without redrawing an unchanged list. Use the application clock for all timers.
The [loopback tests](../tests/discovery.c) exercise shared delivery, expiry,
invalid packets and retry after a bind failure.

### Network review

- A lobby slot confers no world access. Exchange mode capabilities before
  launch. Start compatible waiting peers together by default. A late arrival
  waits for host Lua to grant a role. Validate the ordinary game and material
  handshake again before streaming.
- The host sends ordered roster snapshots on change. Publish initial admission
  after the host gameplay script has initialized its shared data. This gives
  clients the first team and round assignments when they enter gameplay.
  A request that launches a game ends the menu network pump before it sends
  any admission snapshot. Keep the gameplay handshake behind the snapshot
  granting access. Identify streams on the wire because asset and input
  channels can cross a return to the menu. A published return to waiting
  changes the stream identity. Switching between player and spectator changes
  the input generation while preserving the stream and its acknowledgments.
  Retire local prediction through the last sent sample so an unconfirmed
  action cannot reappear after promotion.
- Reject gameplay controls from spectators at the host. Separate lobby
  requests let a spectator ask to change teams. Check sender identity from the
  connection. Release disconnected slots and their pending input before reuse.
- Returning to the menu keeps the connection open. A host tick limit ends
  the session and flushes a final view even if normal pacing skipped that tick.
  Waiting peers have no stream to drain.

## One host tick

[main.c](../src/main.c) owns the clock. When several ticks are due, the
application services events, networking and drawing between batches without
dropping steps. A tick always advances the simulation by 1/60 second. Neither
wall time nor rendering enters the CPU step.

1. **Seal the frame.** [session.c](../src/session.c) selects inputs for the next
   tick. Each slot contributes a sample, a departure or nothing. A connection
   can remain in the lobby without input or a character.
1. **Run host gameplay.** [game_play.c](../src/game_play.c) exposes the last
   completed world to Lua. Startup runs once, followed by membership changes,
   requests in sender order, pending prop events, due timers and `game.on_tick`.
   Lua can replace samples, change characters and active zones, and queue up to
   256 world commands. The host applies commands in order before player edits.
1. **Assign terrain.** [frontier.c](../src/frontier.c) captures chunk requests
   against the old grid origins, arranges grids and routes completed chunks to
   their new owners. It projects player footprints into overlapping grids before
   any grid steps.
1. **Apply edits.** [sim.c](../src/sim.c) installs arrivals, determines activity
   and resolves pending explosions. It applies player edits in ascending slot
   order. [rigid.c](../src/rigid.c) advances prop fuses and burning masks,
   repairs fractures and resolves grips before kicks.
1. **Move matter.** Each grid runs fall and lateral spread, pressure, rising
   gases and reactions in order. Box2D advances players, props and projectiles. The
   solver stamps final masks, displaces matter, advances existing particles and
   checks leaks and heat contacts. The grid then handles liquid mixing, stains,
   player heat and outstanding impact damage.
1. **Publish.** After all grids and damage handlers succeed, the session commits
   staged script state, public topics and zones. It publishes the completed
   frame and any required snapshots. Network acknowledgments refer to the
   original actions even when Lua changed their effects.

C owns physics, replication and rendering. Lua owns game policy. For example, a
[damage handler](../LUA.md#damage-events) runs synchronously while a struck
pixel still belongs to its piece, so it can prevent carving. The next tick
reports fracture and explosion events to Lua. The
[timing wheel](../src/timers.c) orders equal deadlines by insertion and checks
one of 1,024 buckets per tick. Gameplay must avoid wall time, viewport state and
unordered table iteration.

The shell material sets hardness and the native response to damage.
This keeps per-pixel blast processing in C and lets fragments use the same
rules after a checkpoint. A dent searches a 9 × 9 neighborhood for a connected
destination. Checking the ring around the source avoids a flood fill per hit.

A blast collects approved hits before moving any metal. To preserve the
thickness of a rail, [the solver](../src/rigid.c) moves contiguous strips in
local columns, then rows. A strip already displaced in the first pass stays
put in the second. Distance, angle and thickness limit travel to five cells.
Single-cell joints stay fixed. Adjacent strips can slide by at most one cell
relative to each other, keeping their overlap. This bounds work per mask
without adding joints or a solver pass to ordinary ticks.

Each moved cell carries its temperature, paint and grip. The piece stores the
bent image as a private skin so shared art stays intact. The moment of the
displacements about the center of mass gives an off-center blast a bounded
angular impulse. The regular repair pass refits the collider after the batch.

### Material and motion

[Lua definitions](../LUA.md#defining-materials) supply the ordered catalog for
both roles. [The compiler](../src/game_material.c) assigns IDs before
resolving products, so the order of references and Lua hash keys cannot affect
the result. Publication follows complete validation. Hosts check the catalog
fingerprint on join. Rule and state hashes include simulation properties.
Exact RGB and alpha values enter the join check separately. The threshold for
picking through a liquid also affects simulation. The
[default game](../demos/default/materials.lua) owns all named substances.

The references for pair reactions and named groups were Noita's
[material definitions](https://noita.wiki.gg/wiki/CellData) and
[tag system](https://noita.wiki.gg/wiki/Modding:_Tags_System). Pixelfall uses
flat Lua records with explicit solid, powder, liquid and gas behavior. A
directed pair can change either or both cells. Assigning tags to props and
player slots independently lets the game choose which entities respond to
the same source.

**Storage and cost.** The game has 253 IDs, in declaration order. Air and
two collision markers occupy the remaining byte values. Timed powders, liquids
and gases have a maximum lifetime of 1–255 active ticks. Each new unit gets
a starting age from zero through one quarter of that maximum, rounded down.
The simulation samples once from the world seed, world coordinates and creation
tick. Generated terrain uses tick zero regardless of load order. This spreads
expiry across ticks without a random draw on each timer update.

The material grid and timer ages occupy two contiguous byte arrays in tile order.
The second array adds 3,686,400 bytes (3.52 MiB) per simulation grid. The host
can move an ID and age together as a [CellUnit](../src/sim.h). Ordinary swaps
skip the second array when neither input has a timer or temperature. Frozen
chunks retain age data for tiles containing timers or conductors. Drop ages
and temperatures pause in flight.
Reservoirs emit fresh units.

The engine indexes an array of 256 [material records](../src/material.h) by
ID. Each record keeps motion, transitions and rendering data together. A
timer tick leaves row masks, collision data and viewer IDs intact. Digests
include the second plane for tiles containing either kind of state. Startup
expands tag selectors into a 254 × 254 directed table of three-byte reaction
records. Per-source bit masks retain contact rule order. Material groups and
liquid presence use four 64-bit words.
The simulation keeps each tile's liquid histogram outside the smaller records
that it scans on every pass. Props and player slots have 64-bit tag sets.
Each mask pixel carries a burn age or stored heat through movement, dents,
fragmentation, sleep and checkpoints. Pair and contact lookups require no
allocations or Lua calls.

The grid reaction sweep reads exposed prop pixels through the collision raster.
Before movement, the solver visits active pieces in storage order and
applies the same directed rules and heat pairing to reactive materials.
Rotation can map one local pixel to two cells. A bounded bit set keeps only
the first exposed sample in row order for each source pixel. Cold shells
with only liquid targets skip the pass when no tile in reach contains liquid.
The catalog flame stays on the mask for the burn pass. Other products leave
the mask and enter empty grid cells, so a liquid covering a background pixel
keeps priority. The solver
repairs reaction damage alongside impacts after movement. Detached roots
start moving on the next active tick. This keeps the fall space of intact
trees out of the active area until a cut or fracture needs it.

**Each unit of matter has one owner.** It resides in a grid cell, a prop mask, a
reservoir or a particle. A splash removes liquid from the grid in the same
transfer that creates a drop. Landing returns the unit. Coverage and paint add
no mass. The transfer ledger tracks additions, removals, conversions, ejections,
landings and spill searches separately.

- **Cells.** Each 64 × 64 tile stores one material byte per cell. Gravity scans
  whole rows bottom up, left to right on odd ticks and right to left on even
  ticks. Denser grains and liquids sink through lighter liquids. Falling grains
  also swap with the catalog flame, preserving its timer. Marking both ends
  of a swap prevents a second move in the same pass. Gas rises in a top-down
  pass. Each non-flame gas cell samples the seed, tick and world position to
  pick a side and has a one-in-four chance to try drifting sideways before
  rising. The reaction sweep checks quenching, pair rules, heating and expiry.
  An ignition that turns a powder into a different powder samples the seed,
  tick and world cell to choose an optional one-cell sideways shift into air.
  The sweep reserves the resulting cell to prevent chain propagation in scan
  order. Explosives queue through their cell state until the next tick.
- **Connected liquids.** A spreading edge can draw from anywhere along its row.
  Under an overhang, a flood fill compares column pressures across the connected
  pool and transfers up to 12 units per connected region per pass. An earlier
  four-phase tile scan left vertical faces at tile seams in a 7,200-cell water
  test. Whole-row flow leveled the pool to 11–12 cells deep by tick 410.
- **Skipping work.** Tile counts, row masks and dirty spans skip empty work
  while preserving traversal order. Gravity needs a one-cell halo. Lateral flow
  needs the whole connected row. Moving a prop or opening a seam wakes affected
  rows even if no material byte changed. The [full scan](../tests/sim.c) is the
  reference for these optimizations. These sweeps remain serial
  within a grid. The [host worker pool](#host-worker-pool) runs independent
  grids together.
- **Density and contacts.** A packed row distinguishes the first two liquid
  densities. Another mask identifies cells at other densities so only their
  neighboring contacts need scalar density checks. Diffusion runs every tick
  through four phases that pair neighbors horizontally or vertically at even or
  odd offsets. Each phase samples half of its disjoint pairs. Material presence
  and liquid row masks limit the search to possible partners, including the
  seam on odd phases.
  Staining checks changed rows where liquid borders a solid or a possible prop
  surface. Tiles count sources of prop contacts so a game with no matching
  material present can skip that pass. Active hot liquids and reactive solids
  still require neighbor checks each tick. The room benchmark compares optimized
  and full scans on every step, including the sample chambers. Its separate box
  drops stress the solver and displacement searches.

In a sealed 128 × 128 tank split evenly between water and blood, 781 blood
cells were on the water side of the initial boundary after 600 ticks with
per-tick diffusion, up from 347. On the same machine and build flags, the
optimized room benchmark's 95th-percentile tick took about 1 ms in both runs.

### Heat conduction

Conductors use the age byte for heat. The material catalog keeps timers
and conduction mutually exclusive, saving a third 3.52 MiB grid per world.
Solids store 0–254 directly. Liquids store 160–415 as an offset from 160.
The overlap lets a newly melted cell at 255 lose 96 units before freezing.
Crossing either boundary preserves the remaining heat. Liquid flow,
equal-density swaps, ejected drops and checkpoints carry the stored byte.

The host draws seven solid glow colors over the original surface and uses
overlay ink for molten material, from orange to white. Only changes of
color band require redraws during heating or cooling. The existing art
stream carries that color while the material ID remains available for picking.

The reaction sweep rotates through four sets of disjoint pairs. Odd ticks
pair vertical neighbors and even ticks pair horizontal neighbors. Each axis
alternates even and odd starting coordinates. Each world column and row
uses the world seed to pick a starting parity every 64 ticks. Staggering the
exchanges breaks up straight bands over a flat heat source. Both ends use
the same schedule, so each edge gets a turn in every four-tick cycle.
Only the hotter cell sends, rounding half the difference down. This
conserves heat across tile seams and limits propagation to one edge per
tick. Contacts spend heat in the order of up, left, right and down.

The initial performance experiment used synchronized pairs on an i7-12800H
with GCC `-O2`. A 256 × 128 steel slab took 0.789 ms per tick. A separate
neighbor lookup for the paired edge took 0.930 ms. Checking every edge
each tick and transferring one eighth of the difference took 0.862 ms.
Each result is the median of three 240-tick runs on one core with hashing
disabled. Initial heat at each cell was `(59 * x + 7 * y) % 220`. The all-edge
variant also allowed heat to travel multiple cells in scan order.

The [room benchmark](../experiments/room.c) on the same core measured
1.048 ms at p95 for the original build and 1.077 ms with conduction
support on the same original scripts. The initial boiler with synchronized
pairs and the molten steel sample took 1.098 ms at p95. These are single runs of
600 ticks each. The benchmark checks the optimized and full scans against
one another on every tick.

A separate test used 96 anchored default trolleys in air (32,832 steel
pixels). A tick took 1.63 ms for cold carts and
2.88 ms for carts starting at 160 heat per pixel. One heated cart took
0.124 ms. These are medians of three 300-tick runs on one i7-12800H core
with GCC `-O2` and hashing disabled. The same brush inputs before prop
reactions took 1.62 ms for 96 carts and 0.109 ms for one. The test isolates
heat processing and excludes fracture and liquid displacement.

The [boiler](../demos/default/map/room.lua) has a steel floor 58 cells wide and
two cells thick. Above the pipe, one-cell teeth alternate with one-cell gaps
that let water reach the sides of each tooth. A 24-cell-wide pipe extends 12
cells below the floor, with an eight-cell-wide tip touching a 16-cell-long
layer of lava. Ice coats the teeth and floor to protect cold steel from rust.
The ceiling condenses rising steam and returns water to the reservoir. The pipe
gives the player time to refill the reservoir after the tip starts melting.

In the initial layout, removing one heat unit per water contact every tick let
part of the floor rust in one of 96 isolated runs. At one unit every four ticks
the floor survived all 18,000 ticks for seeds 0–95. With seed 57017 the first
steam appeared at tick 203 and heat peaked at 225 over 18,000 ticks. Draining the
tank then melted the first steel 181 ticks later.

The propane boiler uses a four-cell lava contact and an exposed steel
stem. The steel floor spreads the heat across the propane pool. Boiling draws
heat from the floor, and the ice ceiling returns the gas as liquid. The pipe
stayed solid and retained its propane charge for 18,000 active ticks with seeds
0–31, and for 108,000 ticks with seeds 7, 21, 28 and 57017. With seed 57017,
running the boiler empty melted the tip. Heating the filled boiler's steel
floor directly ignited the propane.

### Material performance review

The layout experiment compared a packed 16-bit cell (ID in the low byte,
age in the high byte) with separate byte arrays. Each trial covered 900
tiles of 64 × 64 cells. It ran 512 vertical swaps per tile, incremented ages
on timed tiles and copied the IDs into a viewer grid. Timed tiles contained
only timed matter. The table reports median CPU milliseconds per pass across
four trials, each averaging 64 passes with matching checksums.

| Timed tiles | Packed swaps | Separate swaps | Packed aging | Separate aging | Packed copy | Separate copy |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 1% | 0.579 | 0.442 | 0.002 | 0.001 | 0.161 | 0.125 |
| 25% | 0.581 | 0.479 | 0.055 | 0.019 | 0.163 | 0.121 |
| 100% | 0.580 | 0.611 | 0.234 | 0.115 | 0.166 | 0.122 |

Packed cells won the all-timed swap test. Separate ages won the other swap
tests and every viewer copy. The latter also keeps ID-only map generation,
collision queries, snapshots and network deltas contiguous. This favored
separate ages for the grid and compact records for definitions and transfers.

The [room benchmark](../experiments/room.c) used the same sample chambers
and seed for 600 ticks on an Intel Core i7-12800H with GCC `-O2` in the
development shell. Each run checked the optimized grid and digest against a
full scan every tick. These are individual CPU measurements in milliseconds.

| Storage | Tile p50 | Tile p95 | Full scan p95 |
| --- | ---: | ---: | ---: |
| Shared ID and lifetime byte | 0.791 | 0.976 | 10.545 |
| Separate ages, 23 definitions | 0.830 | 1.031 | 10.672 |
| Separate ages, 253 definitions | 0.841 | 1.025 | 10.822 |

The last run appended 230 liquids to the default catalog with 255-tick
lifetimes, expiry to air and random selection disabled. Keeping the scene
identical isolates the effect of a full catalog. The 0.006 ms difference
between the two separate-age p95 results is too small to infer a speedup.
The [capacity test](../tests/materials.c) separately mixes 244 distinct
timed liquids in one pool, checks each age and restores a checkpoint.

With separate ages the four-peer full-map estimate fell from 4.505 to
3.004 Mbit/s. This measures compressed grids in the experiment, before
transport overhead. On this build a world grew from 40,284,520 to
44,370,520 bytes, including liquid counters. A catalog takes 230,552
bytes. Snapshot and input sizes stayed constant. The 192-box stress test
took 9.014 ms at p95 in water and 24.345 ms in oil. In oil 56 of 180 ticks
exceeded the 16.67 ms budget. These measurements predate the displacement
search changes below.

### Game scene benchmarks

Sampled `-O2 -pg` host runs of the default demo, Depths, the regions travel trace
and the falling-props cave showed different costs as the worlds changed.
The default run sampled liquid equalization, flow and material reactions. The
cave spent most of its sampled time rasterizing and stepping bodies. Depths
also sampled terrain generation when the player jumped between landmarks.

The [game scene benchmarks](../experiments/scenes.c) preserve these
interactions in fixed input traces. Floodworks runs equalization with two
liquids, breakwaters and floating cargo. Sawmill Fire drives reactions and
support searches while collapsing structures alter the same tiles. The survey
expedition exercises generation, freezing and reinstallation along with the
snapshot and peer-view pipeline. The host and two scouts share terrain before
splitting, and later return to their original sites. Each scout has a separate
baseline and uses the [network encoder](#view-updates-and-stalls).

Quarry Blasts adds the combined crater, terrain partitioning and blast impulse
path. Freight Yard drives roller contacts, slippery surfaces, player grips and
brittle liquid cargo in one shared grid. Castle Siege adds projectile sweeps,
prop damage and Lua-driven player damage under ongoing view publication. The
foundry combines heated terrain and prop masks, liquid steel flow and cooling
water in the same ticks. The traces check that these interactions happen before
accepting a run. The host, view encoding and compression timings let the same
workloads expose both simulation spikes and the cost of publishing busy views.

Salvage Docks couples moving sealed cavities with liquid displacement and
buoyancy, while divers and floating punts share the recovery basins. Timber
Slide exercises pass-through powder under rooted masks, then gives the falling
crowns ordinary terrain and powder collisions. Storm Response keeps all five
player grids busy while the outposts are staffed and checks that edited gates
and deployed booms survive regrouping at the depot and a return to the
outposts. Split and regroup tick timings expose the cost of transferring active
world state alongside the per-peer view timings.

#### Tick costs with local displacement searches

We ran `make bench-scenes` on an Intel Core i7-12800H with GCC 16.2, `-O2` and
seed 57017. The baseline is one run with rules revision 102. The updated
columns report the higher value from two runs of revision 103 with the same
scripts and settings. Times are in milliseconds. P99 covers host simulation.
Peak includes view encoding and compression on ticks that publish peer views.

| Scene             | Old p99 | New p99 | Old peak | New peak |
| ----------------- | ------: | ------: | -------: | -------: |
| Falling Props     |  14.306 |  10.264 |  17.083 |  10.707 |
| Floodworks        |   1.220 |   1.147 |   3.158 |   2.313 |
| Sawmill Fire      |   5.954 |   2.746 |   7.256 |   3.032 |
| Survey Expedition |   8.413 |   6.559 |  22.635 |  14.209 |
| Quarry Blasts     |   7.887 |   5.481 |   8.860 |   8.930 |
| Freight Yard      |   3.042 |   2.465 |  10.805 |   6.564 |
| Castle Siege      |   1.869 |   1.606 |   7.182 |   4.675 |
| Foundry           |   2.283 |   2.184 |   6.184 |   5.061 |
| Salvage Docks     |  16.011 |  11.359 |  21.806 |  15.875 |
| Timber Slide      |   1.891 |   1.610 |   4.168 |   3.285 |
| Storm Response    |   8.904 |   6.535 |  27.927 |  13.267 |

Each updated run stayed within 16.67 ms for all 5,910 host ticks, including
1,365 ticks with peer views. The two runs matched on every final primary-grid
digest. Liquid landing order can change subsequent interactions, so the same
inputs may produce different work counts across rules revisions. With the
new search and compression settings the combined compressed views grew from
18,391,819 to 19,445,073 bytes across the five publishing scenes.

In two runs of `make bench-room` the tile and full scans agreed on all 600
ticks. The 192-box oil test went from 19.828 ms p95 and 38 overruns in 180
ticks to at most 12.081 ms p95 and zero overruns. All four box tests repeated
their final digests. These CPU measurements exclude network and display latency.

The five-process split trace in `make bench-regions` measured 9.729 ms host
p99 and 11.625 ms peak on loopback. All four viewers reached tick 840.
The host sent 1,686,328 application bytes over 14 seconds of play, averaging
0.964 Mbit/s including joins. This average does not isolate steady traffic or
measure presentation latency on a physical LAN.

### Host worker pool

One [pool](../src/workers.c) serves a session. The owner submits jobs backed
by caller storage and can claim a pending job on wait. Idle threads sleep.
Each phase joins all jobs before the next one borrows the storage. The default
uses up to five threads including the caller, enough to run all five players'
grids together. A single-thread run has no pool. Thread counts and queue state
stay out of saves, recordings and digests.

- **Separate grids.** Run scripts, transfer ownership, route arrivals and
  project player inputs before dispatch. Each job steps one grid, with its
  own cells, scratch and solver. When a job needs a new Box2D world ID,
  a prop event or a damage handler, it pauses. The host handles these calls
  synchronously in grid order. This keeps Lua on its owning thread and
  preserves immediate damage responses. On failure the host skips queued
  grids and joins running ones without dispatching their remaining calls.
  On success it combines the grid digests in order and publishes snapshots.
- **One grid.** At 128 awake bodies, the solver can dispatch Box2D tasks to
  the same pool. With at least 8,192 foreground samples and 32 pieces, workers
  can also measure buoyancy from the previous stamp in batches of up to 512
  pieces. The host applies the results in piece order. Smaller jobs run
  inline. Grids running concurrently keep their internal steps serial to
  avoid nested waits.
- **Peer views.** The host stages game data and updates shared replica
  references. Each [encoder](../src/encode.c) reads a verified snapshot,
  advances a private baseline and compresses into a separate buffer. The
  host queues the results through ENet in slot order. Extra buffers are
  allocated on demand and reused. Joins, shutdown and the scripted regions
  fixture with its single reusable crop send one view at a time.

An experiment that projected prop masks into private pixel lists still needed
an ordered pass for coverage, corner seals, stains and displacement. Copying
and merging the lists gave no consistent gain in Falling Props. The direct
raster pass stays serial. Box2D's own scheduler sped up heavy solves, but
creating a pool per grid would multiply thread counts during splits. Its task
callbacks let the same threads serve both simulation and view encoding.

We compared the serial engine at `cbe80b8` with the five-thread default on
an Intel Core i7-12800H. Both builds used GCC 16.2 with `-O2`, seed 57017
and the same five performance cores (`taskset -c 0,2,4,6,8 build/scenes`).
Each entry is the median of three runs' p95 elapsed times in milliseconds.
Tick covers all host ticks. Publish covers only ticks that also encode and
compress peer views and includes the host tick. Both exclude network and
display latency.

| Scene             | Old tick | New tick | Old publish | New publish |
| ----------------- | -------: | -------: | ----------: | ----------: |
| Falling Props     |    9.479 |    8.605 |           — |           — |
| Floodworks        |    1.077 |    1.079 |           — |           — |
| Sawmill Fire      |    2.505 |    2.591 |           — |           — |
| Survey Expedition |    0.764 |    0.690 |       1.066 |       1.072 |
| Quarry Blasts     |    4.958 |    4.576 |           — |           — |
| Freight Yard      |    2.180 |    2.209 |       5.369 |       3.362 |
| Castle Siege      |    1.450 |    1.601 |       2.742 |       2.045 |
| Foundry           |    2.110 |    2.114 |           — |           — |
| Salvage Docks     |    9.891 |   10.230 |      12.453 |      11.821 |
| Timber Slide      |    1.508 |    1.528 |           — |           — |
| Storm Response    |    3.958 |    1.496 |       4.926 |       1.917 |

Storm Response kept five grids busy at once. Its p95 host tick fell by 62%.
Freight Yard spent most of its publication time preparing four views. That
work fell from 3.405 to 1.223 ms p95. In Falling Props the solver took 30%
less time in total, while the whole tick fell by 9% at p95. Some scenes
spent more time on simulation, including Castle Siege and Salvage Docks.
Both still finished publication ticks faster. Survey Expedition saw little
change in total publication time.

All three five-thread runs stayed within 16.67 ms on every tick. In a
separate comparison with hashing enabled, recordings and compressed views
matched the serial engine byte for byte at 1, 2, 5 and 8 threads across
5,910 ticks and 1,365 publications.

### Rigid bodies and particles

The [Nix build](../flake.nix) pins Box2D 3.2.0 in scalar single precision with
fast math and contraction disabled. Each grid has its own solver when
needed, at 16 cells per metre. Fast contacts can split a tick into shorter
steps. The solver reapplies forces at each step and applies impulses only once.

A prop's durable shape is its material mask in original local coordinates. Cuts
and fire remove pixels. A four-neighbor flood fill identifies fragments in
row-major order. The largest rooted fragment keeps the piece ID. If none is
rooted, the largest fragment keeps it. The first pixel breaks ties. This
principal fragment inherits the script instance and timer. Other fragments
receive new IDs and inherit motion at their centers of mass. A grip follows its
local pixel until that pixel disappears.

[Terrain cuts](../LUA.md#cutting-terrain-into-props) use the grid's flood
scratch before the step. A row-major scan collects the selected source IDs.
Before partitioning, the engine clears one layer of selected cells touching
the outside of the cut, including diagonal neighbors. Open cells and newly
trimmed cells share a marker so removal cannot propagate inward. This leaves
clearance around curved edges without cutting gaps at automatic splits.
Each flood visits up, left, right and down, leaving neighbors that would exceed
the mask dimensions for later floods. Bounding each flood keeps long strips
intact across tile boundaries. The optional fracture pass seeds a crack from
the tick and the first cell, then trims one side of each safe seam. Each shard
gets a tight crop. All children of a flood have storage before their terrain
is cleared. A single raster pass publishes the whole batch to later commands.

Solids with [`detach_min_pixels`](../LUA.md#falling-terrain) share the
cut partitioner. Losing a solid contact or a fixed anchor marks adjacent
detachable cells in tile row masks. If a grid moves after host edits, only
marked chunks carry these masks to their new owner. The host drains marked
tiles once after impacts in tile, row and column order. An idle tick tests
one flag. Placing or loading terrain alone does not start a search.

A four-neighbor flood crosses detachable materials until it finds fixed
terrain, a closed boundary or an already supported cell. All queued cells
then share that result for the rest of the batch. An unsupported island
uses its visit marks as the cut mask, preserving thin spans without a rim.
The host checks support before splitting by material and prop dimensions.
It clears transferred collision bits for checkpoint reconstruction and
refits dirty colliders before the next solve. A large edit can still visit an
entire connected structure and create several bodies in one tick.

An explosive can request a circular terrain cut in its prop definition.
At detonation the solver clears the crater and scatters loose matter before
cutting the remaining solids. The new shards join the same impulse pass as
nearby props, so the entire blast resolves in one tick.

A crack splits the connected region containing the hit. The game seed, tick,
piece ID and local hit index determine a jagged line through that pixel.
Two adjacent pixels at the hit seed floods on opposite sides. A second pass
assigns pockets to their nearest connected side so holes and narrow bridges
cannot create extra shards. Further branches divide the largest shard near
its center. Repair treats the resulting boundaries as broken bonds. This
preserves the shell mass even on thin props. Shifting free fragments outward
by 0.45 cells keeps touching collider corners from locking together. Their
separation velocity is proportional to the offset from the original center
of mass.

A shell with a shard material converts undersized fragments to loose matter.
It can also chip pixels from one side of a seam where the grid has room and
the pixel's remaining neighbors stay connected around it. Each converted
pixel transfers one unit to the particle queue before replacing the mask.
After restamping, new debris settles into open cells. Covered debris follows the
usual particle landing rules. The repair pass leaves pixels in the shell if
their launch cells are outside the active window or the queue lacks capacity.

A prop can deposit liquid in an enclosed cavity when it spawns. A flood fill
from the mask perimeter identifies exterior air. Placement checks the selected
interior cells before installing either the shell or the liquid. Pending map
placements preserve this operation through checkpoint restore. Once installed,
the liquid belongs to the grid and can flow out through breaks in the shell.

When a thin shell rotates, adjacent grid cells can sample diagonally touching
pixels on opposite sides of a corner. The rasterizer covers the exterior cell
with the wall pixel on its local row. This keeps a small bottle sealed through
the turn and gives a hit on that corner a stable target. A cut that connects
the pocket to the outside removes the seal.

The solver rebuilds colliders from surviving pixels and refits dirty terrain
before motion. Foreground props displace liquids and collide with players.
Background props support powder while players and liquids pass through.
Players can pass through each other.

Rooted background props are static, so the solver keeps their pose without
creating shapes. The Lua option `collide_while_anchored = false` also excludes
them from powder support and displacement. Their masks still draw behind
colliding props and take cuts and fire damage. The default firs use this
option. Fracture creates shapes for detached pieces before they start moving,
and their masks start blocking powder.

#### Terrain surfaces

Support propagates upwards from solids through powder. Exposed piles need
colliders within reach of a player or prop. Outside that reach a second pass
tracks covered columns downwards. At tile seams it follows grain columns up
to the first solid or gap. Supported grains under a solid roof join the
surrounding solid, so a sand deposit inside soil can share a single box with
it. Digging underneath opens the gap and lets the grains fall. Sand on a
stationary prop keeps its carrier's collision group.

The [surface fitter](../src/rigid.c) scans each 64-cell tile for neighboring
columns with a common base. It splits at gaps, height changes greater than
one cell, changes of carrier and transitions between exposed powder and
solid. That last split keeps a glass shard from changing friction along a
whole rock ramp. The fitter considers spans at least six columns wide.
It leaves straight rock faces that fit in one taper to the row pass.

On a shallow ramp, two or more evenly spaced steps at least three columns
apart define one line through the midpoints of the risers. Extending the
line to the tile boundary keeps the incline continuous across a seam.
Longer plateaus at either end stay flat.

For other profiles with at least three cells of relief, each segment connects
column centers from left to right as far as the intermediate heights stay
within three quarters of a cell of the line.
Each segment forms a convex polygon down to the base. At the outer ends the
low side extends half a column. The high end keeps up to one cell level to
support a box at a narrow crest. On a 45-degree incline that ledge narrows
to half a cell to preserve the angle. The grid retains the original pixels.
Cliffs, thin ledges and irregular overhangs can still need several shapes.

Sand slopes use friction 2. With the default prop friction of 0.6, the
geometric mean exceeds 1 and holds a resting beam on a 45-degree pile. A
walking player follows the surface without a separate upward push on each
step. The horizontal motor steadies an idle character on walkable static
slopes and leaves steeper faces free to slide.

#### Slippery contacts

A single fitted collider can span ice and rock. The two ends of a beam
can also touch different liquids. The [Box2D patch](../box2d-friction.patch)
keeps the mixed coefficient for each point separately in both solver paths.
The callback runs for new and recycled contacts so changing the liquid
preserves the cached geometry. It samples half a cell horizontally and a
quarter cell vertically for oil and half a cell into the supporting face
for terrain. Foreground props displace oil. If oil touches both ends of a
continuous row of the same prop, floor contacts under that row also count
as immersed. This covers contacts where the terrain is split across tiles.

For slippery contacts on a flat floor, the solver ignores the shared
corner between tiles so a sliding beam or rounded foot can cross without
catching. A step at the boundary still blocks motion. Slippery contacts
cap friction at 0.04. A prop wakes if a newly slippery contact can no
longer supply the friction that held it in place. Either the shell or the
prop tag makes all of its shapes slippery, including after fracture.

Characters keep full walking force on slippery footing or with an oil
coating so they can push props. Releasing the controls reduces horizontal
speed by one subcell per tick on odd ticks. Reversing direction applies
that reduction every tick until the character stops. Low grip also disables
the joint that normally holds an idle rider. The host and local predictor
sample the rounded body before and after movement. Oil takes precedence over
water within each sample. Player records include the remaining coating time
and confirmed slippery footing for prediction on props.

#### Prop masks and remaining terrain

The row fitter consumes 64-bit rows from top to bottom, starting at the
leftmost remaining run. It follows overlapping runs downwards
and fits a straight line to each side. At row distance `y`, an edge displaced
by `x` cells admits slopes strictly between `(2x - 1) / (2y)` and
`(2x + 1) / (2y)`. Integer cross products intersect those bounds. The longest
accepted prefix keeps every occupied cell center inside and every empty center
outside, including holes. Each side extends half a row at either end and clips
to the mask boundary. Box2D gets one convex polygon with up to six vertices.

One edge must move at least three cells across at least four terrain rows or
five prop rows. If either side moves four or more cells per row, the ends
cross or Box2D merges a corner, the fitter can use a shorter slope or a
rectangle. Rectangles extend down as far as the original run fits. Masks wider
than 64 cells and remaining cells in tiles with cargo groups use labeled
rectangles.

For smoothed props, each surviving pixel contributes its own mass, center and
moment of inertia. The same mask handles grips, damage, buoyancy and liquid
containment. The default glass bottles retain their short rectangular steps.
The [bottle tests](../tests/prop_def.c) exercise transport through rotation,
breakage and spills.

Props can declare a roller diameter to replace round feet at the bottom of the
mask with circles. The default trolley uses this to cross tile seams and slopes
without catching on the stepped wheel outline. Low rim friction approximates
a freely turning wheel on the same rigid body as the chassis. Drags with
less than one roller radius of vertical error pull through the center of mass
to avoid levering the handle up or down over small changes in height.
Refitting after a cut uses the surviving mask to decide whether each foot
still fits a circle.

#### Collider measurements

The [room benchmark](../experiments/room.c) drops 96 diamond masks onto 32
rock ridges. Toggling one buried cell per ridge forces a refit every tick.
The table shows initial polygon counts and median times in milliseconds over
seven runs of 120 ticks on one Intel Core i7-12800H core with GCC `-O2`.
The triangle experiment split each fitted polygon into a fan. Collider and
solver times use Box2D's timer. Total CPU time includes the rest of the tick.

| Fitting method | Polygons | Colliders | Solver | Total CPU |
| --- | ---: | ---: | ---: | ---: |
| Rectangles from cell labels | 4,256 | 165.99 | 82.06 | 575.66 |
| Rectangles from bit rows | 4,256 | 147.83 | 82.48 | 549.80 |
| Triangulated slopes | 896 | 30.43 | 48.17 | 290.61 |
| Convex slopes | 256 | 24.39 | 9.07 | 268.64 |

The largest savings came from rebuilding long slopes and solving contacts
between sloped masks. Each flat box already uses one polygon. In three runs
of the room benchmark, median tile p95 was 1.192 ms with labeled rectangles
and 1.191 ms with convex slopes. For 192 boxes in water the corresponding
figures were 9.043 and 9.014 ms, and in oil 25.876 and 25.415 ms. These
differences were within run-to-run variation.

A second comparison measures the surface pass against the row fitter alone.
Each run edits one buried cell in each of 32 tiles every tick. Each dune has
one falling box. The rounded hills isolate terrain rebuilds. The table gives
initial polygon counts and median total CPU milliseconds per 120 ticks for
seven alternating runs on the same core.

| Scene | Row polygons | Surface polygons | Row CPU | Surface CPU |
| --- | ---: | ---: | ---: | ---: |
| Sand dunes | 2,076 | 100 | 160.92 | 42.34 |
| Rounded hills | 288 | 192 | 29.18 | 22.90 |
| Diamonds on rock ridges | 256 | 256 | 256.80 | 255.96 |

Most of the gain on dunes came from refits, which fell from 129.75 to
14.20 ms. The diamond case was within run-to-run variation. These timings
measure repeated edits. A stationary landscape can reuse its colliders.

#### Buoyancy and cargo

Liquids with density at least 100 support buoyant shells. The solver samples both ends of each mask row
to estimate displaced volume, then accounts for cargo and liquid trapped in
recesses. An off-center load creates torque. Cutting the floor out of a boat
changes both its collision shape and how much liquid it can displace.

The engine samples poses at 1/256 cell and rotation components at 1/16,384,
rounding ties away from zero. Foreground coverage takes priority, then lower
piece IDs. A central grip on a loaded prop pulls through its center of mass and
damps spin. An end grip still applies torque.

Loose cargo stays in the grid. After the solve, moving foreground props
first account for sealed pockets. A flood fill labels each pocket in the
local mask. Open masks skip this work until edited. Liquid and powder that
still fit inside the same pocket stay put. When a wall overtakes a unit,
the engine tries to move it to a free cell in that pocket, bottom row first
and left to right. This also handles rotation and loads clear of the floor.
A blocked route or a lack of space leaves the unit for ordinary displacement.

For the remaining cargo, each loaded prop matches upward-facing pixels to
the same local pixels in its previous mask.
In piece ID order, working from the leading column back, the engine shifts
each supported stack by its floor pixel's displacement. It checks the route
and destination before moving any part of a stack. Arrivals cannot move
again during this pass. A carried drop cancels the pending splash at its
source. Liquid exposed above the prop and around its exterior counts as
surrounding fluid. This keeps sinking props from pulling a pool along.

Intermediate poses test rows containing liquid, gas or sources before mapping
the swept mask to local pixels. Swept masks launch spray from remaining impacts.
Displacement starts with a breadth-first search for nearby space. After the
covered cells and 4,096 more positions, liquid searches follow the first newly
queued neighbor in up, left, right, down order. The local search lets water
flow around a submerged lift to refill the space behind it. The upward
preference often reaches the surface without scanning the whole pool.
Alternatives stay queued for dead ends. Grains keep breadth-first order.
A sealed cavity retains blocked units for retry. [Particles](../src/particle.c)
travel in ID order and check crossed cells to prevent tunneling.

## World storage and activity

World positions are signed 32-bit cell coordinates. Floor division puts `x = -1`
in tile −1, column 63. A chunk holds one tile of terrain. A moving 50 × 18 tile
grid gives Box2D a nearby origin and keeps player subcell positions compact. At
tick boundaries the host shifts grids by whole tiles or splits a group along a
gap between players.

**Each installed chunk belongs to one grid.** Overlapping grids share
presentation data at the same tick. A brush can affect both sides of a partition
because each grid applies the part on its own installed tiles. Physics stops at
the partition until the grids reunite. A rigid prop must fit in one grid. During
rearrangement the host transfers masks, poses, velocities, grips and drops and
rebuilds collision geometry. A grip ends if its prop enters cold storage.

A grid move clears occupied terrain and the age planes of timed or conducting
tiles. New chunks enter empty tiles in batches by row. Tile edges, anchored
objects and existing edits use individual writes to preserve seam collisions,
staining and ownership. The host keeps up to four extra snapshots until the
session ends. Each new visit refreshes every tile, reusing unchanged loading
pages and their clear masks.

### What advances

The host combines three sources of activity before stepping a grid.

- Each participating character contributes a 640 × 384 cell rectangle plus 128
  cells on every side, rounded outward to whole tiles.
- Physical tool targets and
  [scripted zones](../LUA.md#keeping-world-zones-active) can keep distant areas
  active. Zones reuse existing coverage in creation order. The host adds grids
  for uncovered portions.
- Swept prop bounds, connected stacks and impending blasts extend the work for
  the tick without renewing the grace period.

Overlapping tiles advance once. A resident tile stays active for 120 ticks after
losing its last source of regular activity. An unneeded grid can freeze
immediately. Paused edges close to transfers, bodies retain velocity and timers
on frozen matter stop. Reactivation resumes from that state without catching up
missed ticks. The global clock and Lua timers continue.

Rising gas can vent at the top edge of an active tile. The tile above and its
left and right neighbors must all be loaded, inactive and empty of grid
material. This uses the prefetched halo and allows one tile of upward clearance
and one tile of drift in either direction. Props are ignored for that clearance
check. A foreground prop can still block the exit cell. Venting removes the
source cell and writes nothing into the paused tiles.

Camera position, window size and prefetched data never activate terrain. A
viewer can follow another slot or hold a world position on an existing grid.

### Generation and loading

At startup each process loads `init.lua` in LuaJIT. Games can finish local setup
in `game.on_role`. Only the host, including solo and replay, calls
`game.on_world` with the seed. Games use this callback to prepare assets and an
ordered [map plan](../LUA.md#map-generation). [Native layers](../src/terrain.c)
and scripted landmarks share one synchronous [loader](../src/map_loader.c). This
lets generators use the game's Lua state and assets. A large batch can delay the
host tick. Replacing the plan affects future generation only.

The host prefetches terrain one second ahead of moving players and one tile
beyond the active area. Normal requests take two ticks. `--slow-chunks` uses
seeded delays of 180–240 ticks. A grouped landmark arrives together in row-major
order. The host closes unloaded chunks to movement, edits and transfers. Viewers
see a loading pattern over solid cells.

Installation wakes newly open seams and preserves live edits. A map prop waits
until its whole footprint fits on installed terrain in one grid, then gets one
placement attempt. Keeping pending placements with the anchor chunk prevents a
removed prop from reappearing after travel.

The host retains evicted terrain, wall art, props and off-grid arrivals in
memory. [Host queries](../LUA.md#reading-the-loaded-world) can read completed
sleeping chunks without waking them. [Frontier](../tests/frontier.c),
[activity](../tests/activity.c) and [map tests](../tests/map.c) cover grid
shifts, pauses, delayed arrivals and reunion.

### Seed hierarchy

A menu uses `--seed` or a random unsigned 64-bit seed from the operating system
(`getrandom` on Linux and `BCryptGenRandom` on Windows).
The host's selection determines the world seed at launch. Direct runs take
`--seed`, then `game.seed`, then a random seed. Replay uses the recorded seed.
Lua receives it as a decimal string to preserve all bits.

[`seed_word(parent, index)`](../src/seed.h) computes a SplitMix64 draw directly.
[Stable child IDs](../src/seed.c) give each system and rule its own sequence. A
new sibling leaves existing draws unchanged. Use `seed_event(rule, tick, key)`
for events with stable world-cell, piece or player keys. Keep visual draws
separate from simulation.

For a landmark, derive one seed from its type and world anchor. The
[default map](../demos/default/map/terrain.lua) uses
`rng.seed_xy(rng.seed_word(map_seed, 1), x, y)` at the castle's top-left cell.
Pass that same decimal seed to the
[castle generator](../demos/default/map/castle.lua) at a different origin to
reproduce its cells and wall art. The [relocation test](../tests/seed.c) checks
this across two games.

### Future on-disk world saves

Frozen chunks currently last for the session. The
[planned disk store](pixelfall-plan.md#persist-cold-chunks-on-disk) would index
them by signed coordinates and revision. Each immutable revision needs edits,
remaining timers, prop masks and state, pending placements and exact asset
versions. Save-local references must survive reuse of runtime slots.

A background write may release memory only after durable commit and only if the
revision is still current. A chunk that wakes during a write keeps its newer
edits. On return, validate the latest saved revision, rebuild runtime handles
and install at a tick boundary. Keep the boundary closed until then and record
the delivery tick for replay. A failed read must surface an error so generation
cannot silently overwrite saved edits.

## Recording and replay

A recording needs the same engine build, Lua
code and generator modules. Its header identifies the scene, load mode, seed,
rules fingerprint and initial digest. Scripts still come from the game
directory. A seed alone recreates pristine content under the same rules.

Ordinary play steps accepted inputs directly. During recording, the host encodes
and decodes each [frame](../src/frame.c) **before Lua transforms it**. Playback
decodes the same inputs, repeats the callbacks and advances exactly one tick per
frame, including empty frames. Both use the same chunk schedule.

Frames and network messages encode multibyte integers in little-endian order. A
frame starts with a 64-bit tick and a one-byte slot mask. If any input falls
outside the starting rectangle, all slots switch from 16-bit to signed 32-bit
coordinates for that frame. Bit 6 of each control byte selects a material
brush. In that case the operation byte carries the material ID. Otherwise it
selects an action or a prop placement. Local and wide samples use 11 and 15
bytes respectively. Each record carries the frame, post-step digest and
primary grid's tile hashes. Scripted gameplay also records lobby membership and
incoming requests by slot, including host-local requests. An explicit end marker
distinguishes a finished recording from a truncated one.

The 64-bit digest combines material tiles in row order, players in slot order,
activity and loading state, rigid bodies, contacts, particles and transfers. For
moving grids it includes origins and off-grid history. Script verification
covers explicit private state, public topics, requests and replies, membership,
zones, pending prop events, timer count and serial. Pointers, timing,
presentation and network queues stay outside the digest.

Playback stops at the first mismatch. Check that tick's tile hashes, inputs,
wakeups, random keys and solver order before changing expected values. Changes
to traversal, generation or interactions require a rules revision in
[`sim_fingerprint`](../src/sim.c). [Regression tests](../tests/regression.c)
compare the optimized simulation and delayed views with a full scan.

### Local checkpoints

A [checkpoint](../src/checkpoint.c) preserves enough state to resume a fixed
room, including the completed frame, material, age and wall rows, activity, players,
masks, grips, paint, particles and the Box2D snapshot. Restoring contacts,
sleeping bodies and warm-start impulses matters for the next collision. The
reader checks the checksum, digest and solver references before replacing the
live world.

[Session checkpoints](../src/session.h) require a verified tick after startup,
state hashing and the same build and initial room. They exclude moving grids,
region sessions, pending requests and live Lua timers. Lua closures stay in the
VM. The separate station experiment uses the world codec to freeze individual
pages.

## Streaming a local view

Automatic sharing, explicit LAN play and scripted traces use the same
[ENet transport](../src/net_enet.c). The host occupies slot zero. Up to four
peers connect directly. The handshake checks the protocol version, simulation
fingerprint, game name, interactive or scripted mode, requested stop tick, width
and camera. It cannot establish that the Lua sources are identical. Scripted
viewers leave control of the trace with the host.

| Channel | Delivery              | Carries                                  |
| ------- | --------------------- | ---------------------------------------- |
| Control | Reliable, ordered     | Handshake, views, replies, Lua data, end |
| Input   | Unreliable, sequenced | Movement, pending action and drag target |
| Assets  | Reliable, ordered     | Texture requests, data and retirements   |

Control and assets have independent ordering and acknowledgments.

### Input and confirmation

The client samples at 60 Hz. It converts pointer positions from the last
presented view to signed world cells, so a queued edit survives scrolling and
grid shifts. The host retains controls for two missed ticks. For remote
players it holds a drag at its last target for up to eight missed ticks.
The host keeps a remote character moving for up to twelve missed ticks
(200 ms) when the last two samples agree on a direction and the character
received that direction on the previous tick. This excludes buttons used for
other purposes by scripts, such as the magnet in Salvage, which has no
character, and automatic jumping in Courier, where Lua replaces the steering.
A received release takes effect on the next sealed frame.

The default tools request a native color cursor for the local brush, grip or
placement center. The viewer scales the cached pointer to the displayed
cell size and the window system moves it between redraws. The caption
appears after 50 ms at rest to avoid trailing the pointer. The viewer
restores the selected system shape when the tool stops requesting a pointer.
Remote cursors, placement outlines and the fallback for unavailable native
cursors use the game frame. The fallback draws the placement center and
shows captions immediately.

A numbered press repeats with fresh movement until a view acknowledges it.
The host accepts each action number once per connection. An acknowledgment
confirms processing even if an occupied site prevented placement. A pending
grab with no later queued press can also carry the current drag target as two
signed 32-bit world coordinates. If several samples arrive before a tick,
the host picks at the original point and saves the newest target. After a
successful pickup the next tick can move the object even if its sample is
lost. If a host script changes the operation or pickup point, the host
discards the extra target, including on retries. Retries can steer the
original grip through a keyboard tap. A release, a new scripted pickup or
the first ordinary sample ends that steering. The recording contains the
sealed grab and drag inputs, so playback needs no packet timing information.

Disconnect clears pending controls and requests. The host seals a departure
before publishing a replacement player's first view. Reconnecting starts new
input sequences and a fresh baseline. The host queues the final view before
`END`. Host departure ends the session.

### View updates and stalls

1. **Join.** The host sends a baseline for the current tick, including the
   visual seed, texture bindings, placement geometry and full public state. The
   client builds a [StreamView](../src/stream.h) without generating terrain or
   running Box2D.
1. **Choose the crop.** Acknowledgments carry the next requested camera and
   width. Both endpoints use the confirmed crop for decoding. For interactive
   play, two extra live tiles per side cover easing and previews. A further ring
   holds prefetched tiles at their last transmitted contents. Returning to live
   coverage sends changes against those contents. Eviction or a grid origin
   change discards the affected tile baselines.
1. **Encode changes.** Each peer's baseline is its last **queued** view.
   [stream.c](../src/stream.c) writes base and target ticks, cumulative sample
   and action acknowledgments, the grid origin, actors, cursors and grips. It
   sends XOR differences for changed material, art and four masks marking
   pickable pixels, airborne matter and both prop layers. Art uses uniform fills
   or changed rows. Both endpoints XOR cell bytes directly against the
   queued baseline. Age-only changes stay on the host. If the crop, poses,
   pixels and skins are unchanged and no motion samples are due, the host
   sends an empty actor mask. The client reuses the confirmed view, advances
   the clock and acknowledgments, and clears old motion samples.
1. **Pack the update.** [encode.c](../src/encode.c) groups nonzero bytes
   into runs across the game prefix and view. A three-byte little-endian
   length gives the expanded size. Read skip and run lengths from the front
   and literals from the back until they meet. Each length takes one byte.
   A skip of 255 extends the gap without starting a run. Trailing zeros are
   implicit. Up to 64 packed bytes go directly on the wire. Larger
   packed updates use Zstandard level 1 if it saves space. Dense updates where
   packing saves no space and updates above 512 KiB use Zstandard
   directly. The latter limit bounds the extra scan during terrain loads.
   One mode byte selects the decoder. Both sides reuse view scratch space.
   For compressed packets the receiver checks for a single complete frame
   with a known decoded length before growing its buffer.
1. **Confirm.** The client checks lengths, ticks, acknowledgments, references
   and game data before publishing the layers together. It applies every queued
   delta in order. An invalid update ends the connection with the last complete
   view intact. [Stream tests](../tests/stream_check.h) compare visible layers
   and poses to the host at the same tick. Only a full simulation can verify the
   world digest.

Each sender checks the actors and masks it encodes. A moving avatar, a visible
grip or a changed live mask requests a view every tick for the next 15 updates.
This covers a throw after release and brief pauses where subcell motion leaves
the same pixels covered. Quiet views update every second tick. A newly accepted
action can trigger a view at either cadence.

All three queue slots can carry consecutive motion updates. When three views
remain unacknowledged, the sender combines unsent changes into the next update
for that peer. In interactive play the next 30 queued views have a two-tick
minimum interval while any earlier view is in flight. A drained queue can
immediately resume 60 Hz. Newly accepted actions bypass the interval. A final
or requested stop tick can force a send even with a full queue. A lost fragment
can still delay later views on the ordered channel.

For example, a viewer with a full queue can miss the exact tick of a beam cut.
When space opens up, the host sends the surviving pieces and the cumulative
acknowledgment. Retrying the same numbered cut during the stall cannot fracture
them again. Other viewers keep advancing independently.

### Lua messages

A late joiner should see the current score without replaying past scoring
notifications.

- [Messages](../LUA.md#client-and-host-messages) preserve send order. Client
  requests ride on reliable view acknowledgments. The host derives the sender
  from the connection and collects outgoing events even on skipped views. Peer
  batches allow 8 KiB per destination per tick or view. A backlog holds 65,535
  bytes. Overflow of one viewer's outgoing backlog disconnects that viewer.
- [Public topics](../LUA.md#public-state) carry current values. The first view
  sends a snapshot. Later views send changes and deletions, or another snapshot
  when smaller. The [replica store](../src/replica.c) shares sorted pages of up
  to 64 immutable records between committed state, tentative writes and peer
  baselines. Changing one score copies the page directory and the affected
  page's record references.

Both paths use the same [binary codec](../src/game_data.c). Sorting object keys
by byte value gives reproducible output. The [reader](../src/binary.c) validates
encoded values before delivery. Clients install state before running
[gameplay callbacks](../LUA.md#gameplay-callbacks) once per confirmed view.
Redraws and prediction cannot trigger them. The
[recovery test](../tests/net/recovery.c) covers skipped views, private replies,
slot reuse and final delivery.

### Texture delivery

A [texel](../src/texture.h) stores inline ink or a 16-bit image ID and 16-bit
source offset. Walls and props share a composited art plane. Plain and loading
tiles share read-only [pages](../src/art.h) until the first edit. Props retain
their own masks, baked art or shared references, and paint overrides through
fracture and storage. Rendering never depends on a recycled Lua handle.

Terrain cuts resolve wall images at transfer time. A baked byte holds palette
ink or a sampled shade from the original coordinates. For a shade the overlay
packs the source material and shade into one inline texel. This keeps brick
lines and grain attached through rotation and lets the viewer shade a fallback
shell like the original material without changing its collision properties.

**Shared images** have stable session IDs. A joining viewer starts with an empty
catalog. The host prioritizes requested bindings and preview masks, then live
tiles, other requests, the prefetch ring and speculative pushes. Each viewer can
have four outstanding asset messages totaling at most 72 KiB. Small images
travel in batches of up to 64 images and 24 KiB before compression. Larger
images travel alone. Batches up to 24 bytes travel raw, as do larger ones
that Zstandard cannot shrink. Requests and retirements use a five-byte
message for three or more consecutive IDs, carrying the inclusive endpoints.
Scattered IDs use a sorted list. Retirements use the same ordered channel.
A missing image falls back to bare material. Its arrival can improve a paused
frame without changing collision masks or the delta baseline.

**Private images** can use 128 reusable [dictionary slots](../src/skin.h).
Replacements and retirements carry versions and travel with the tile update.
Before a tile leaves live coverage, both endpoints convert its private
references to inline ink. Reusing a slot cannot change a sleeping tile.

In a local [`make bench-assets`](../experiments/assets.c) run, pushing 2,000
images of 32 × 32 pixels each to four loopback viewers cost 5,309,492 host
application bytes. Pulling the same images took 1,768 viewer bytes including
acknowledgments, down from 17,256 with individual IDs in each request.
Retiring 2,000 consecutive images takes five bytes per viewer. A separate
trial moved one 32 × 32 image through 120 views. Inline ink used 122,395
encoded bytes and a dictionary slot used 17,247, including the first transfer.
Both decoded to the same pixels.

### Local presentation

[view.c](../src/view.c) handles SDL3 events and Vulkan presentation on the main
thread. During interactive play the local host draws the latest verified
snapshot so a sealed input can affect the same draw. Scripted traces and
replays normally draw two ticks behind. Each of the three snapshot slots
tracks dirty tiles and clears its old overlays before reuse. The renderer can
draw a completed state repeatedly without advancing physics.

The client decodes, acknowledges and delivers each update to gameplay
immediately. A windowed client keeps one extra confirmed view (7.94 MiB).
Before applying a validated delta it copies the tiles changed by the preceding
delta, including new cache slots and baked sleeping tiles. It keeps each
picture's skin definitions, grips, actors and camera together.

If two consecutive updates arrive between draws, the client can show the
intermediate tick first. It can stay one tick behind while packets arrive
regularly and spend that tick on a late arrival. The first and final draws,
larger gaps and missing intermediate ticks go straight to the newest view.
Updates that deliver game data, run a view or lobby callback, execute a
console command or change the character list also draw the latest view so
Lua and the displayed frame agree.

The client previews local movement against the displayed cells and foreground
masks using up to 16 samples since that picture. This covers a 155 ms round
trip with several extra ticks between views. Beyond the limit the client keeps
the first 14 steps and reserves the last two for queued presses and recent
held samples. If both slots contain presses, the final press carries the
latest steering. Keeping the earlier path avoids rewinding a walk on release.
Once the one-second history runs out, the client uses the confirmed pose.
Pending edits have a separate tint. Only the host resolves pushes, damage and
terrain changes.

The client records the sample number at each local press. The network resends
the oldest tap until acknowledged, but replay can apply the next queued tap
on the first available sample after the press. This lets a jump follow a kick
without waiting a round trip. Action numbers suppress duplicates when a retry
arrives. Movement continues during custom actions. The host alone interprets
their Lua effects. Both roles run the movement controls in
[player.c](../src/player.c). A slow-moving character up to half a cell above
support can jump through a brief contact gap at a terrain seam.

The host can hold one input through a late packet and receive several samples
the next tick. When the same sample appears in successive views, the client
counts the ticks the host continued in the same direction. When the host
times out the input, the count stops growing and stays with that sample.
The client skips that many matching movement steps at the start of replay,
stopping at a direction change, a queued tap or the newest command. The
skipped samples remain available for pending edit previews.

Views can also skip intermediate ticks. Following the approach in
[Quake III](https://github.com/id-Software/Quake-III-Arena/blob/master/code/cgame/cg_predict.c#L367-L544),
the client compares the previous displayed position with the replayed position
at the same input sequence, in world subcells. Each new sample removes a
quarter of this error, up to one cell per axis, and rounds the remainder
toward zero. The new movement applies in full. At the prediction limit, a
replacement sample keeps the remaining offset without adding another step.
Obstacles block the offset, and landing clears its vertical component.
Corrections larger than a full 16-step flight (24 cells) on either axis apply
immediately. This covers a host acknowledging a burst of commands before
finishing the corresponding simulation ticks.
Riding, missing history and role changes clear the offset. Only drawing uses
the adjusted position. Every replay still starts from the confirmed state.

The rider's velocity includes motion from the body underfoot. Replaying that
velocity against a stationary mask moves the rider toward the leading edge of
a moving deck. The host samples the same Box2D point velocity used by the
walking motor, including rotation. A flag in the actor mask adds two bytes
for the receiving player's horizontal support speed in subcells per tick.
The flag also covers vertical lifts with zero horizontal speed. A second flag
in the spawned player mask marks coasting after contact ends. The host tracks
this state every tick, so a hidden cursor or skipped jump tick cannot leave
the client following a deck after a jump.

The client starts walking, jump and flight previews in the deck's frame of
reference. It keeps passive motion with the prop during a fall and any fast
slide until the rider lands at walking speed, jumps, swims or flies. When
following the local character, camera easing and stride animation use the
client's 60 Hz clock. A burst of acknowledgments cannot freeze the camera
or advance it by multiple ticks in one frame.

#### Predicting moving props

The host collects up to 128 foreground body masks from the final raster pass.
It reserves space for each player's grip or the piece under their visible
pointer, even at rest. It skips footprints larger than 64 × 64 and pieces over
painted walls whose hidden texels the client cannot restore. Only bodies
entirely inside live coverage qualify. The local target goes first even with
an empty network queue. When a peer has views in flight or is recovering
from a full queue, moving bodies follow, starting with the central 256 × 256
cells of the view, then other bodies in raster order. The limit is 32 records
and 3 KiB per view.

Each 11-byte record gives a bounding box, velocity at its center in subcells
per tick and spin in 1/256 radians per tick. The client extracts the pixels
from the confirmed foreground. If several bodies share the box, extra bits
identify the exact rows of the selected piece. No body identifier survives
across views. A cut or a newly sleeping piece can simply drop out of the next
forecast.

[forecast.c](../src/forecast.c) matches a local grip to its foreground mask.
Before confirmation it can also preview a direct hit on a pickable pixel.
Near misses and player pickups wait for the host. Only the first sample of
a numbered grab picks the anchor. The client keeps local drag targets
separate from the transmitted press so the next sample can steer a pickup
even while an earlier tap awaits confirmation.
The preview tracks suppressed press retries separately from idle samples
so a hotkey can interrupt a pull without showing a dropped prop.
The client converts each world target to the displayed grid and applies
the [host pull impulse](../src/pull.h) at the moving anchor for up to
16 samples. A stationary mask stays put without a local pull.

Acknowledging a batch of retries can shorten a pull before the host has
moved the box as far as the preview. For an unchanged target and action
number, the client can reuse consecutive identical pulls from the last draw
within the same 16-step limit. It stops when the grip is as close to the
target as before, rounded to cells, or a step makes no progress. Each step
uses the new collision geometry.

For passive motion the client estimates one-way delay as half the outstanding
input samples, ignoring the first two samples of round-trip delay. Repeated
draws of the same view advance with additional input up to eight ticks.
The client captures other props and the rider at this point before finishing
the local pull. Passive draws at the same confirmed tick and horizon reuse
the projected tiles and rider displacement. A new projection starts
from the confirmed view in a temporary Box2D world. Runs of pixels
form boxes for the moving bodies. Nearby solid cells and the remaining
foreground form static obstacles. A rounded body represents the local rider.
The simulation uses four substeps per tick. It cannot anticipate the next
force, cut, fluid interaction or other player's input.

The renderer inverse-samples each transformed mask and moves material, art,
picking and grip points with it. Moving foreground covers fluid, airborne
drops and background art. The renderer reserves 1.03 MiB per client for
copies of edited tiles. Exceeding 48 tiles or 1,024 boxes discards the whole
forecast for that draw. Confirmed views, acknowledgments, Lua gameplay
events and delta decoding remain independent of the forecast.

[Snapshot buffering](https://gafferongames.com/post/snapshot_interpolation/)
separates presentation from arrival timing. The body prediction experiments
in [Rocket League](https://media.gdcvault.com/gdc2018/presentations/Cone_Jared_It_Is_Rocket.pdf)
and [Factorio](https://factorio.com/blog/post/fff-412) illustrate the value
of collision geometry and the difficulty of predicting other bodies. In a
controlled trolley trial using the exact shape, pose, velocities, terrain and
rider, a four-tick Box2D preview missed a deck point by at most 0.12 cells
around impact (ticks 106–119). Extrapolating the last two positions missed by
up to 28.82 cells. The solver still missed by up to 3.04 cells during the push.
The streamed approximation below uses only visible pixels and motion samples.

Lua owns local controls and UI. Camera easing, text layout and the
[minimap](../src/minimap.c) stay local. Each viewer remembers terrain sampled
from its displayed crop. Client world queries exclude prediction, loading
placeholders and the stale prefetch ring.

### Replication benchmark

[`make bench-replication`](../experiments/replication.c) runs one ENet host
and one joining client in a single process over UDP. The
[driver](../tests/replication.sh) runs each scene directly on loopback and
through a relay with 65 ms base round trip, 0–12 ms added jitter each way and
1% datagram loss. The relay uses seeded traces. Scheduling and packet counts
can still change which updates arrive together.

`make bench-replication-stress` runs the same scenes through a 100 ms relay
with 0–25 ms of added jitter per direction and 5% loss. The relay also
reorders and duplicates packets, drops a six-packet burst and blocks both
directions from 2.90 to 3.15 seconds after the first client datagram. The
driver checks the loss, burst, duplication and reordering counters in both
directions. It checks the outage on the upstream link because the client
sends every tick. The host may already be waiting for acknowledgments.

Each stress trial lasts 240 ticks with scoring from tick 30. At tick 150 the
client requests 65 small textures, crossing the 64-ID batch boundary near
the outage. After scoring, the trial drains the queues, compares every image
with the host and verifies retirement. With the host paused at tick 240,
one ordinary broadcast must bring the viewer to tick 239 or 240. The final
broadcast must bring it to tick 240. Both checks compare the confirmed
pixels and poses with the host at the matching tick.

In a stress trace the host accepted the grab on tick 38 and the viewer
learned that on tick 56. Waiting for confirmation before sending a drag
target left too little time to lift the block. Another run lost the grip on
the third missing sample. In six alternating pairs of 150-tick trials under
this relay profile, the original client and host missed all six lifts. The
extra target and bounded hold allowed all six to succeed.

In a 240-tick run with texture requests, all five scenes recovered and
matched the final host views. Peak displayed view age ranged from 35 ticks
in Trolley to 130 ticks in Other. A missing reliable fragment can block the
ordered channel for longer than the outage itself.

The [fixtures](../tests/scenarios.h) use the default demo's prop definitions.
In **self** the joining player stands on a five-layer wooden pyramid and
pulls the central base cube up and sideways. In **other** the host pulls it.
In **ceiling** a rock slab breaks into shards above a hovering player.
**Trolley** accelerates a rider over a cliff through a bounce, rotation and
ejection. **Storm** combines the remote grab with six collapsing slabs.
[CPU tests](../tests/scenarios.c) verify the events, compare three-tick
predictions to holding the same view in each scene and check the confirmed
cache after each forecast. A separate steering test withholds the pickup
reply for 16 samples while the client flies right and drags a box upward.
It compares every preview with the same actions run immediately on the host.
The grip must start moving on the first drag and track the host vertically
within two cells. The character must stay within one cell horizontally.

Each standard trial runs for 150 ticks at 60 Hz. The client samples once per
tick and prepares a draw 10 ms after the scheduled tick start. Scoring compares
the result with the current host state on ticks 30–150. Tick 29 supplies the
preceding picture for the first motion comparison. Each trial reports two
rows against the same received packets. The confirmed row shows the latest
displayable foreground with local input prediction. The forecast row adds
Box2D prop and rider projection. The trial drains the ordered stream and
verifies that the final view matches the host exactly.

- `hold` counts draws with unchanged foreground pixels, including natural
  pauses. `stall` counts holds while the host's foreground changed in the
  same live area. `skip` counts confirmed tick jumps greater than one. `age` is the
  maximum age of a displayed confirmation in ticks. `late` counts draws that
  missed the tick deadline.
- `mask-%` divides total mismatched foreground pixels by the sum of both
  foreground pixel counts across all scored live tiles and draws. `player`
  measures mean distance in cells between local and host player positions.
  `peak` is the largest distance the rider or player moved between two draws,
  in cells. It includes real motion and corrections.
- `kbit/s` covers application downlink over the whole trial after joining.
  `send` and `draw` are mean microseconds spent in host broadcast and client
  prediction over the full trial. The harness excludes rendering and scanout.

The table gives medians of three runs on one machine with the standard
65 ms relay. Each pair shows the confirmed row followed by the forecast row. Both
use the same pacing and received data, so downlink is common to both.

| Scene   | Holds / 121 | Mask error (%) | Player error (cells) | Downlink (kbit/s) |
| ------- | ----------: | -------------: | -------------------: | ----------------: |
| Self    |      69 → 8 |   19.35 → 4.46 |          2.47 → 0.89 |             628.3 |
| Other   |      72 → 7 |   20.26 → 4.84 |          2.88 → 0.94 |             573.5 |
| Ceiling |      71 → 7 |  38.88 → 18.48 |          1.66 → 1.66 |             670.8 |
| Trolley |      66 → 2 |  78.70 → 17.26 |         19.42 → 1.20 |             241.5 |
| Storm   |     76 → 18 |  34.74 → 30.32 |          2.97 → 1.27 |           2,304.6 |

Direct loopback had zero player and mask error in all five scenes. In table
order, median holds were 2, 2, 4, 0 and 1. With the impaired link, median
client prediction time with forecasting ranged from 0.10 to 1.05 ms per
draw. In Trolley the confirmed tick jumped by more than one on a median
of 55 draws. Prediction reduced the median peak step from 73.42 to 17.33
cells. Ceiling fragments moved more continuously while the flying player's
position stayed the same in both rows.

Storm's mean player error fell, but its median peak step grew from 6.07
to 6.91 cells. The remaining mask error and the traffic for even one
viewer make this scene a useful stress test for the
[physical Wi-Fi trials](pixelfall-plan.md#qualify-multiplayer-on-physical-wi-fi).

Separate runs used a headless host and a Lavapipe window under Xvfb. A Lua
fixture pushed the trolley over a cliff with the client riding inside. Over
displayed scene ticks 30–138, both runs without prop prediction repeated the
rider's rounded world position on 49 draws. A four-tick cap reduced repeats
to 12 and 14, but the largest single step rose from about 37 cells to 38 and
43 cells. The ordered channel could stall longer than the forecast. With
an eight-tick cap, three runs gave 7–10 repeats and 21–28 cells at peak.
At this cap the five impaired benchmark scenes all showed fewer holds than
at four ticks. Mask error rose slightly for Self and Storm. These are short
trials with varying packet schedules. A longer outage can still cause a
visible correction.

In exploratory runs with a four-tick prediction horizon, gravity and
spin alone gave 12.59%, 11.16% and 33.50% mask error for Self, Other and
Ceiling. Adding collision geometry reduced those to 9.80%, 8.97% and 29.23%.
Trolley was nearly tied and Storm favored free flight by 1.21 percentage
points. The passive forecast starts at half the pending samples and
advances as new input arrives during stalls. Increasing the queue to six views let
older confirmations accumulate. Updating outer tiles at 30 Hz while central
tiles ran at 60 Hz reduced direct Storm traffic from 5,182 to 4,100 kbit/s,
but introduced 4.47% error there and 1.93% in each pyramid trial. Keeping the
whole confirmed view on one tick preserves moving shapes across tile edges.

### Measured application downlink

[`make bench-stream`](../experiments/stream.c) encodes two views of the same
360-tick run with seed 57017. It decodes each packet and checks the live
tiles and poses against the same host tick. One player cuts the beam while
another hovers over the dunes. The encoder sends early on new actions and
forces the final tick.
Rates below count encoded view data and one tag per update, in decimal kbit/s
per peer. They exclude joins, Lua data, separate asset transfers, transport
overhead, retransmissions and uplink.

The adaptive run assumes prompt acknowledgments. It sent 356 live views near
the beam and 188 over the dunes. Of these, 186 dune updates reused the view.
The largest adaptive updates were 1,565 bytes near the beam and 4,923 over
the dunes.

| Rate     |  Beam | Dunes |
| -------- | ----: | ----: |
| Adaptive | 389.8 |  10.3 |
| 60 Hz    | 391.4 |  13.7 |
| 30 Hz    | 217.9 |  10.1 |
| 15 Hz    | 125.4 |   8.3 |

The benchmark's `direct Zstd` column compresses the same updates, including
repeats, at level 1. At adaptive cadence this used 556.8 kbit/s near the beam
and 12.8 kbit/s over the dunes. Without repeats the dunes used 19.9 kbit/s.
Replaying player commands would require clients to reproduce the host's
off-screen simulation and contact state. Repeating only confirmed pixels
and poses keeps that work on the host and still allows each peer to skip
different ticks.

#### Encoding trials

The five publishing scenes in [`make bench-scenes`](../experiments/scenes.c)
produced 4,320 peer updates at seed 57017. The table counts encoded bytes
before transport headers. All 11 scenes matched their baseline final
primary-grid digests.

| Scene             | Direct Zstandard | Runs and repeats |
| ----------------- | ---------------: | ---------------: |
| Survey Expedition |          438,503 |          410,526 |
| Freight Yard      |        4,756,036 |        3,233,110 |
| Castle Siege      |        2,029,545 |        1,639,525 |
| Salvage Docks     |       12,508,017 |        8,901,891 |
| Storm Response    |        1,512,913 |        1,115,766 |
| Total             |       21,245,014 |       15,300,818 |

To isolate the byte layout, we replayed the original 416,934,772 bytes of
XOR updates without the repeat operation. With level 1 compression, a
bitmap plus literals used 15.80 MB. Interleaving variable-length gaps with
individual literals used 18.15 MB. Separating gaps and literals used
15.24 MB. The selected run format used 15.32 MB with its mode byte and
large-view fallback. It reduced the moving private image trial from 23,561
bytes with individual gaps to 17,247. Skipping compression entirely on the
same scene packets would have taken 85.75 MB with the selected layout.

All 4,320 captured updates decoded byte for byte. The median of three
passes through the captures took 213 ms of CPU time to encode and 118 ms
to decode, compared with 293 ms and 160 ms using direct level 1 compression.
These totals exclude tile differencing, view application and network I/O.
Survey Expedition took slightly longer to encode. Large terrain updates
still dominate its traffic.

We trained a 16 KiB Zstandard dictionary on up to the first 4 KiB of each of
999 compression inputs from the separate beam and dunes runs, across all
four cadences. On the five held-out scenes it increased the total from
15,316,725 to 15,398,115 bytes. The protocol needs no trained dictionary.
These measurements cover application payloads. Scene mix, request order
and network stalls can change the savings. In one direct loopback run of
`make bench-replication`, Storm still used 3.98 Mbit/s for one viewer,
above the proposed 2 Mbit/s aggregate target for normal play.

#### Presentation trials

A loopback trial used a headless host and a Lavapipe client under Xvfb with
seed 57017. A scripted client in the default demo placed a size 16 box,
grabbed it and swept the target horizontally over 200 cells. Over 324 draw
intervals with a grip, a 30 Hz stream repeated the tick 162 times and skipped
a tick 162 times. With adaptive delivery all 324 advanced one tick. Peak
horizontal grip travel fell from 18 to 9 cells per draw. These counts measure
ticks at `window.on_draw` and exclude display scanout.

A second trial added CPU work every seventh tick to Quarry Blasts. Across
430 draw intervals the newest confirmed tick repeated 11 times and jumped
twice as far on 11 others. On the same arrivals the displayed tick repeated
once and advanced one tick on the other 429 draws. Longer stalls can exhaust
this buffer.

In a separate 540-tick Quarry Blasts run with one fixed camera at (384, 410),
encoding a view every tick took 2.08 ms at p99 with Zstandard level 8, 0.50 ms
at level 3 and 0.45 ms at level 1. Level 1 used 4.87 MB against 4.26 MB at
level 8. These timings include tile encoding and exclude sockets and rendering.

An earlier loopback stress test with four clients, staggered joins and a
two-second pause on one client measured 1,901,755 host application bytes in 7.5
seconds (2.03 Mbit/s). All four reached tick 450. The average includes joins, so
it cannot establish whether steady traffic meets the proposed 2 Mbit/s target.

The [simulated Wi-Fi test](../tests/network.sh) exercises loss,
reordering and an outage over loopback.
[Physical Wi-Fi qualification](pixelfall-plan.md#qualify-multiplayer-on-physical-wi-fi)
will measure radio contention and time to presentation.

## Evidence and limits

The [stream](#measured-application-downlink), [asset](#texture-delivery) and
single-process station measurements used an i7-12800H, GCC 16.2.0 with `-O2 -g`
and Zstandard 1.5.7.

### Gate trace

In the [gate test](../tests/gate.c) with seed 57017, all five characters stand
on a wooden gate. Two players cut opposite ends at tick 2, freeing a single
799-pixel prop. Water crosses the original gate line at (275, 516) on tick 11.
The area below peaks at 6,462 water cells on tick 70. The gate drops into
the hearth with all five players. By tick 250 all five have taken damage,
none is burning and no hearth embers remain.

### Beam trace

The `--beam-test` script adds a 104 × 10
wooden mask above the right tank. With seed 57017 the
[beam test](../tests/beam.c) checks conservation, streamed views, a full scan
and file replay through tick 360.

| Tick | Observation                                                      |
| ---- | ---------------------------------------------------------------- |
| 2    | Two players free the center gate as piece 2.                     |
| 11   | Water reaches (275, 516).                                        |
| 75   | The first player ignites 49 beam pixels.                         |
| 80   | The cut leaves 410 pixels on piece 1 and 320 on piece 3.         |
| 81   | The beam and gate have 221 burning pixels between them.          |
| 92   | Players erase both supports. The fragments rotate opposite ways. |
| 103  | The first water drop leaves the grid.                            |
| 225  | The first 13 drops have landed.                                  |
| 360  | The left pieces retain 84 and 8 pixels, the right piece 317.     |

A separate [solver restore test](../tests/rigid.c) saves a resting stack and
beam at tick 120 and a collapse with airborne droplets and pending oil blasts at
tick 145. Each restore must match uninterrupted execution for at least 5,000
more ticks, including contacts, impulses, masks and particles.

### Five-player trace

[`--regions`](../tests/regions.sh) runs a separate
[station simulation](../src/regions.c). The host supplies five scripted slots
and sends each viewer a fixed 10 × 6 tile crop. Each populated page owns a
solver. Walkers transfer on the central approaches. Drains wake their
destination before removing liquid and deposit it after the receiving step.
These traces exercise specific crossings and omit general prop migration,
gameplay callbacks and file recording.

The [travel test](../tests/regions.c) compares every tick against a fully
scanned resident copy. At tick 85 the players split into groups of two and
three. At tick 169 five disjoint guarded footprints cover 700 tiles. A burning
room freezes at 541, wakes remotely at 651 and receives its player at 701. At
785 the groups approach a shared beam and water crosses a tile corner on the
next tick. By tick 1,092 the combined footprint covers 150 tiles. All 63 ejected
units have landed. `make test-regions` adds four loopback clients and a 100 ms
delay on the first cold load.

We ran the two single-process commands from `make bench-regions` on logical CPU
6 with seed 57017 and 840 ticks per scene. Each percentile below is the median
of three runs with alternating scene order. The maximum is the slowest tick
across all three. Times include input, simulation and hashing, with no window or
network clients.

| Scene  | p50 ms | p95 ms | p99 ms | Maximum ms |
| ------ | -----: | -----: | -----: | ---------: |
| Shared |  0.444 |  0.558 |  0.625 |      4.334 |
| Split  |  2.000 |  2.412 |  2.516 |     20.024 |

The split p99 was below the
[proposed 12 ms target](pixelfall-plan.md#proposed-targets-for-normal-play), but
the slowest tick exceeded the 16.67 ms available at 60 Hz. These runs exclude
encoding four views and presenting them on other machines.

### Replication probe

[`make probe`](pixelfall-probe.c) runs a standalone integer automaton for 600
ticks per scene with four in-process replicas. The state estimate takes the
smaller Zstandard level 1 encoding of a 640 × 384 grid with one byte per cell or
its XOR against the previous sample. The command estimate sends up to three
frames per packet for redundancy. Rates are aggregate host payload in Mbit/s.

| Scene                    | State at 30 Hz | Commands at 60 Hz |
| ------------------------ | -------------: | ----------------: |
| Narrow water stream      |          0.234 |             0.288 |
| Five moving tools        |         14.547 |             0.288 |
| Tools in a dense mixture |         22.148 |             0.288 |

State traffic depends on how much changes. The command size is fixed by
construction. The probe assumes a perfect state baseline and idealized command
repairs. It omits solver state, application assets and transport overhead. With
simulated loss and delay, all 7,200 peer ticks matched the host but 36 missed
their two-tick deadlines. `make test-probe` checks the three
[expected digests](../tests/probe.expected).

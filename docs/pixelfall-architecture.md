# pixelfall
## Architecture for a shared, destructible pixel world

**Decision record · 18 December 2026 · Work-in-progress C17 game engine · 2–5 players on a trusted LAN**

The host simulates all active areas once at 60 Hz and sends each viewer a
[local view](#streaming-a-local-view). All network games use this protocol,
including automatic loopback sharing and scripted traces. The host can record
sealed command frames for deterministic file replay.

The first playable test is a room with a water tank, burning supports and a cuttable beam. Two people work on it at once. Both must see the beam split, the same fragments fall, the same water escape and the same exit open. Then put all five players in separate rooms, keep every room busy, and bring everyone back together. This second test determines whether the architecture survives.

**Main risk.** Busy, overlapping views increase bandwidth and encoding work.
Measure encoding time, queue age, retransmission and visible latency on the
intended LAN. The host must sustain the union of active areas while preparing
up to four independent streams.

**Assumptions to verify.** One of five players hosts, identical executable and content at first, 60 simulation ticks/s, approximately 640 × 384 visible cells, and finite activity around players. A distant, unattended region can eventually freeze with its contents saved. The design handles simultaneous activity at opposite ends of a world. Unbounded real-time simulation of every abandoned region would require a different resource budget. All timing and capacity targets below are proposed experiments.

### Navigation

1. [What the references establish](#1-what-the-references-establish)
2. [Choosing a replication model](#2-choosing-a-replication-model)
3. [What the probe measured](#3-what-the-probe-measured)
4. [Engine boundaries](#4-engine-boundaries)
5. [Pixels, rigid bodies and tick order](#5-pixels-rigid-bodies-and-tick-order)
6. [Five cameras in one world](#6-five-cameras-in-one-world)
7. [Wire protocol, playout and recovery](#7-wire-protocol-playout-and-recovery)
8. [Failure modes and alternatives](#8-failure-modes-and-alternatives)

The [implementation plan](pixelfall-plan.md) tracks open milestones.
**pixelfall-probe.c** reproduces the synthetic experiments in §3.

## 1. What the references establish

### Noita, in writing

Petri Purho’s [GDC talk](https://www.youtube.com/watch?v=prXuyMCgbTc) has a **Show transcript** control under the expanded YouTube description. I checked the transcript, including the Q&A. The [GDC Vault entry](https://www.gdcvault.com/play/1025695/Exploring-the-Tech-and-Design) describes the session. The best separate English text I found is [Purho’s 80 Level interview](https://80.lv/articles/noita-a-game-based-on-falling-sand-simulation). [DTF’s illustrated Russian summary](https://dtf.ru/gamedev/99958-tehnologii-i-geimdizain-v-noita-igre-s-simulyaciei-fiziki-kazhdogo-pikselya) follows the talk. Both summarize or expand on the ideas in their own words.

| Jump into the talk | Method described by Purho | Consequence for pixelfall |
|---|---|---|
| [02:48](https://www.youtube.com/watch?v=prXuyMCgbTc&t=168s) | Grains try down and diagonals. Liquids can spread sideways. Gases rise. | Start with local rules whose order is specified. Reserve solver objects for rigid pieces. |
| [04:32](https://www.youtube.com/watch?v=prXuyMCgbTc&t=272s) | A displaced liquid cell becomes a moving particle, then returns to the grid on impact. | Separate ballistic transport from short-range cell updates. Lost droplets are a conservation bug. |
| [05:54](https://www.youtube.com/watch?v=prXuyMCgbTc&t=354s) | Moving masks become contours, simplified outlines and triangles for Box2D. Pixels keep body-local coordinates. | The material mask is durable. Collision geometry can be regenerated. |
| [07:23](https://www.youtube.com/watch?v=prXuyMCgbTc&t=443s) | Lift body pixels, advance the two simulations, place bodies back, eject displaced material. | A falling beam should move water. Rendering the beam on top of water misses the interaction. |
| [08:28](https://www.youtube.com/watch?v=prXuyMCgbTc&t=508s) | Recompute damaged shapes. Static terrain needs outlines near current or impending contacts. | Rebuild on changes to supporting solids and on approaching bodies. |
| [10:29](https://www.youtube.com/watch?v=prXuyMCgbTc&t=629s) | 64 × 64 simulation tiles track dirty rectangles. Four passes allow bounded concurrent in-place work. | Separate the set of cells requiring work from the set whose appearance changed. |
| [13:06](https://www.youtube.com/watch?v=prXuyMCgbTc&t=786s) | The world streams larger 512 × 512 areas. The example keeps about twelve around. | Work scheduling, world storage and packetization have different units. |
| [24:42](https://www.youtube.com/watch?v=prXuyMCgbTc&t=1482s) | Danger reads fairly when a visible material reaction precedes its consequence. | Present heat, fracture, fluid release and damage on a coherent timeline. |
| [28:04](https://www.youtube.com/watch?v=prXuyMCgbTc&t=1684s) | Single buffering simplifies occupation conflicts. | Make cell movement order part of the simulation contract. |

Additional primary material includes [Purho’s Game Developer interview](https://www.gamedeveloper.com/game-platforms/road-to-the-igf-nolla-games-i-noita-i-) on Box2D, Lua and design experiments, [his developer Q&A](https://www.reddit.com/r/gamedev/comments/d93op6/) on CPU simulation, updating distant activity and disk streaming, and the earlier [Fantastic Arcade 2018 presentation](https://www.youtube.com/watch?v=kZsMZjzT0ZM). The [official FAQ](https://noitagame.com/) describes interactions among materials. These sources explain an approach. They do not publish a reproducible worst-case benchmark for five players.

### What the co-op projects actually synchronize

**[Entangled Worlds](https://github.com/IntQuant/noita_entangled_worlds)** is the relevant mod. It handles grid state and many classes of game entities. At revision [b4f12cd0](https://github.com/IntQuant/noita_entangled_worlds/tree/b4f12cd0) the [Lua scheduler](https://github.com/IntQuant/noita_entangled_worlds/blob/b4f12cd0/quant.ew/files/system/world_sync/world_sync.lua) scans 128 × 128 areas with staggered rings and priorities. Its [Rust encoder](https://github.com/IntQuant/noita_entangled_worlds/blob/b4f12cd0/ewext/src/noita.rs) builds runs of material IDs and flags. [Explosion cuts](https://github.com/IntQuant/noita_entangled_worlds/blob/b4f12cd0/quant.ew/files/system/explosion_cuts/explosion_cuts.lua) also send geometric operations to the proxy. These are mod-to-proxy details. They do not imply every area is transmitted verbatim to every peer. [This secondary architecture index](https://deepwiki.com/IntQuant/noita_entangled_worlds/3.2-world-synchronization) describes chunk authority.

Two later changes are especially useful. [PR 507](https://github.com/IntQuant/noita_entangled_worlds/pull/507) describes removing repeated lookups and atomics from pixel processing. [PR 513](https://github.com/IntQuant/noita_entangled_worlds/pull/513) describes the frame spike when queued areas all decode through Lua at once, and a native path. Borrow geometric operations, contiguous data and bounded decode work. A new engine owns the simulation order and can avoid transferring authority between players.

**[Noita Together](https://github.com/Noita-Together/noita-together)** explicitly keeps separate worlds. Its [changelog](https://github.com/Noita-Together/noita-together/blob/main/CHANGELOG.md) covers player ghosts and an item bank. Those are useful examples for social features. They give no evidence that the same pool, wall or falling body can be kept in sync.

### Closest comparisons, ranked by evidence

| Project | Evidence worth using | Limit of the comparison |
|---|---|---|
| **Signs of Danger** · [colliders and rollback](https://www.slowrush.dev/news/rollback-performance/) · [network tests](https://www.slowrush.dev/news/bad-networks/) · [later multithreading work](https://www.slowrush.dev/news/porting-performance-and-playback/) | Closest direct engineering account. The developer reports 3.6 to 0.9 ms average in one optimization pass, with collider reuse and sleeping important. They tested four clients with artificial delay and loss, and later added multithreaded cells. | Developer measurements from different builds. The [FAQ](https://www.slowrush.dev/signs-of-danger-faq/) describes a constrained camera and four officially supported players. No proof of five distant active regions. |
| **Sandustry** · [game](https://store.steampowered.com/app/2764460/) · [playable project](https://lanttogames.itch.io/sandustry) | A useful prolonged workload. Production feeds, heat, phase changes and transport keep materials moving after an initial event. | Product evidence for interactions. No comparable five-player networking measurements. |
| **The Powder Toy** · [source](https://github.com/The-Powder-Toy/The-Powder-Toy) · [benchmark suite](https://github.com/The-Powder-Toy/tpt-bench) | Open reference for material and field interactions. Copy the practice of replaying stress scenes and recording frame times. | Its [multiplayer script](https://powdertoy.co.uk/Discussions/Thread/View.html?Thread=25400) includes manual resynchronization. A shared sandbox is a different guarantee from verified shared terrain. |
| **Pyxis** · [author’s pipeline and demo](https://mrjones16.github.io/Portfolio/projects/pyxisgame.html) | Two clients, deformable Box2D shapes, pixel-preserving rotation and direct LAN support. Useful for mask rotation experiments. | The author lists multithreading as planned. No comparable heavy-load trace. |
| **Sandspiel** · [author’s write-up](https://maxbittker.com/making-sandspiel/) | A compact example for cell representation, rule design and presentation. | A reference for individual methods. No basis for a world-scale co-op performance claim. |

**A useful comparison outside 2D** is [Dennis Gustafsson’s Teardown multiplayer post](https://blog.voxagon.se/2026/03/13/teardown-multiplayer.html). Sending changed voxels failed under heavy destruction. The team ordered deterministic structural commands and budgeted motion updates separately. There is a critical difference here. A one-cell error in a beam pose can redirect water, change what ignites and ultimately kill a player. Any pose used by the grid must be identical at the moment of interaction.

## 2. Choosing a replication model

| Model | Cost grows with | Failure mode in this game | Decision |
|---|---|---|---|
| Host sends visible state and deltas | Area changed, update rate, client count and entropy | Fire, water and debris move at once. Bursts arrive precisely when the deadline is tightest. | **Current network protocol.** Bound each client cache and the number of queued views. |
| Every peer waits for every input | Small input stream, slowest peer’s delivery time | One missing packet stalls everyone. | Centralize final input selection. |
| **Host seals commands, peers replay** | Inputs, external decisions, sum of active CPU work on each peer | A slow client falls behind. Any nondeterministic branch can spread. | Use sealed commands for local replay. |
| Predict and roll back the whole world | Dirty history, rollback depth and mistake frequency | A correction during collapse pays for multiple expensive ticks and solver restores. | Defer until real LAN latency measurements justify it. |
| Peers own nearby areas | Ownership transitions, boundaries, shared contacts | Two players meet as a body spans regions. The engine must reconcile histories. | Avoid multiplayer ownership transfer. |

[Factorio’s server-selected inputs](https://factorio.com/blog/post/fff-147) are a strong model for letting the host advance through a late client. [Fiedler’s lockstep analysis](https://gafferongames.com/post/deterministic_lockstep/) motivates redundant small packets. [GGPO](https://github.com/pond3r/ggpo) and the Signs of Danger experiments show what speculative simulation buys when latency matters. On a LAN try two or three ticks of buffering before accepting the cost of frequent full-world replay.

**Replay contract.** Let `S[t] = step(S[t−1], F[t])`. The host and replay
start at the same verified state and execute each sealed frame once in order.
The digest detects a violation with high probability. A network viewer may
skip intermediate ticks because it receives the resulting visible state.
Normal play applies the accepted inputs directly. Recording encodes and decodes
the frame before stepping, and playback checks the resulting digest. Scripted
beam and region traces also compute digests for diagnostics.

## 3. What the probe measured

The supplied C17 program runs a small integer cellular automaton. Each scene lasts 600 ticks, with one host and four independent in-process replicas. The grid is 640 × 384, one material byte per cell. This intentionally gives a state-streaming design a small representation. It excludes hidden temperature, velocity, solver history, entities and mesh data.

| Scene | Material cells changed per 30 Hz sample, mean | Compressed state, aggregate Mbit/s | State p95 bytes per peer per sample | 60 Hz commands, aggregate Mbit/s |
|---|---:|---:|---:|---:|
| Narrow water stream | 62 · 0.025% | 0.234 | 461 | 0.288 |
| Five moving tools | 12,443 · 5.063% | 14.547 | 19,591 | 0.288 |
| Same tools in a dense mixture | 22,645 · 9.214% | 22.148 | 39,300 | 0.288 |

**How to interpret the comparison.** Every other tick, take the smaller of Zstandard level 1 on the full grid or its bytewise XOR against the previous sample. The baseline is always available in this test. Check every compression round trip. Other codecs, spatial prediction, acknowledged baseline lag and real materials will change the result. The quiet scene actually favors state updates. The dense scene’s p95 sample would need at least 33 pieces at 1,200 bytes per piece before overhead. Treat a whole-frame delta carried by one fragmented message as a poor live transport choice.

The command side packs five six-byte edits, an eight-byte tick and an eight-byte diagnostic hash. A 12-byte header plus three frames reaches 150 bytes. Four unicast copies at 60 Hz give **150 × 4 × 60 × 8 = 288,000 bit/s** after startup. Both columns omit IP, transport, radio overhead, uplink, repairs and startup. Command size stays constant by construction. Actual game frames will need larger coordinates, actions, script commands and repair traffic. These are neither Wi-Fi measurements nor predictions of the full engine’s throughput.

**Integrity versus timing.** Each run sends 2,400 model packets, with a repeatable roughly 2% drop rule, one or two ticks of delivery delay and four consecutive sends suppressed for peer one. A gap at the two-tick deadline triggers an idealized repair one tick later, held during the forced outage. There is no limit on catch-up steps in this model. The same impairment trace repeats in each scene. Per scene, 50 packets dropped, six frames came from repairs, 12 of 2,400 peer ticks missed their deadline and the maximum miss was two ticks. Across all scenes **7,200/7,200 hashes matched**, with byte-identical final grids. That still leaves **36 missed tick deadlines**. Several consecutive misses can share a single visible freeze. It is a reason to test jitter and loss separately from correctness.

**Cost of separating.** A second run measures one machine doing the grid step and digest, with all five tools in one dense room or one tool in each of five independent dense rooms. The median of three runs’ p50/p95/p99 times was **0.85/1.39/1.87 ms** together and **4.63/7.13/8.79 ms** split. These are single-worker full scans of 245,760 versus 1,228,800 cells, including the changing mix as the scene settles. Hardware was a virtualized x86-64 AMD EPYC 9V74, GCC 14.2, `-O3`, Zstandard 1.5.7. The five-room p99 ranged from 7.65 to 9.57 ms. No guard bands, physics solver, rendering, network or target laptops were measured. The result justifies an early split-room test.

```sh
cc -std=c17 -O3 -Wall -Wextra -Wpedantic pixelfall-probe.c -lzstd -o probe
./probe
./probe --cpu
```

Install the Zstandard development headers and library for the build. With unchanged source, the diagnostic grid digests in scene order are `778425f6448d3225`, `9e124464feed42e1` and `c1adf54bf9210009`. Timing varies. The code is a test fixture. Its fixed buffers, simplified particles, ideal repair channel and limited bounds are specific to this workload.

### Shared room experiment

The host seals commands, generates terrain and runs the simulation on one CPU thread.
Run `make bench-room` in the development shell to compare implementations on
the actual room. Both worlds receive the same 600 decoded frames with five
moving brushes. The harness alternates execution order, compares the material
bytes and digest after every tick and verifies every compression round trip.

| Step and hash | p50 CPU ms | p95 | p99 |
|---|---:|---:|---:|
| Scan every tile in every pass and rehash all cells | 1.789 | 2.190 | 2.241 |
| Skip tiles without relevant materials and rehash modified tiles | 1.320 | 1.684 | 1.711 |

Both tables report a run before the player controller on an i7-12800H with
GCC 16.2.0, `-O2 -g` and Zstandard 1.5.7.
The table excludes view extraction, rendering, compression and sockets. Keeping
per-tile counts lets the engine skip empty work while retaining the same
traversal order. Every write updates the destination counts immediately, even
across seams. This also avoids having to serialize sleep or wake queues.

| Live application payload for four peers | Aggregate Mbit/s |
|---|---:|
| 30 Hz Zstandard level 1, smaller of full grid and XOR against previous sample | 3.084 |
| 60 Hz commands with two redundant frames | 0.393 |

These are encoded sizes for this workload. The state alternative gets a perfect
baseline, with no metadata or fragmentation charges. Both omit startup, repairs,
uplink and transport overhead. The command stream stays small through the busy
scene and the measured CPU cost fits the one-room budget. The command row is historical. Repeat on target machines before extrapolating to five regions.

**Current tick contract.** Resolve pending oil blasts, then apply circular
edits in ascending slot order. Placement needs air, ignition also accepts wood
and oil, and erasure always clears. Dig uses a six-cell radius centered four
cells below the player's feet at the start of the tick.
Rock and grid wood stay fixed even when unsupported or submerged. Only
wooden props use the rigid body solver for motion and buoyancy.

Scan whole world rows bottom up, left to right on odd ticks and right to left
on even ticks. Sand, water and oil try straight down, then diagonals in an order
determined by the seed, tick and row parity. Rock and wood seal touching
corners. Sand displaces water, both displace oil and all three displace smoke. Water drag delays
roughly one in four attempted sand swaps. A hash of seed, tick and destination
staggers the grains so broad sheets break up as they sink. Mark both ends of swaps.
Before scanning the row above, spread liquid at each edge. At an air gap,
follow the connected row inward to a cell under the same or a lighter liquid.
Move that cell to the gap and reserve the vacancy for the next row. This lets
a thin film of oil spread along a pool with an uneven waterline. At a submerged
edge, follow the water row to a second layer of water. Swap a unit from that
upper layer with the oil at the edge. Each exchange raises oil and lowers
water, so the interface levels even in a full tank. Each edge advances up to
five cells, stopping at a drop. A single layer on a flat floor rests unless
shifting one cell brings its front back to a drain lip.

Liquid beneath a rock or wood overhang can connect pools with different
surface heights. Flood-fill each such four-connected region of one stationary
liquid once, excluding cells moved during the fall.
Compare column pressures at a common depth using relative weights of five for
water and four for oil. Count oil above water and raise or lower that oil
in its own column as water moves through the passage. If pressures differ by
more than one cell of the connected liquid, transfer up to 12 units per region
from the highest pressure to the lowest. Visit neighbors
in up, left, right, down order and break ties by discovery order. This cap
controls the leveling speed independently of pipe width. A test with two
connected tanks retained a 78-cell difference after 1,200 ticks with row flow
alone. Adding this pass reduced the difference to one cell. A separate
one-cell drain emptied all 632 units from a shallow shelf in the same run.

Smoke rises in a top-down pass, then heat reacts.
Water turns to vapor on contact with fire or embers. This takes priority over
lighting adjacent oil. Freshly ignited wood waits a tick before spreading.
Before the heat pass, select hot tiles with grid wood in the same tile or
across a shared edge. Only those tiles check for grid wood ignition.
Each flame or ember has a 1-in-24 chance per tick to light each adjacent
wood pixel. Sample the seed, tick, source cell and direction independently
of scan order. With one exposed edge, the mean wait under sustained heat
is 24 ticks. A flame can expire before its neighbor catches. Embers still
relight air above them on the staggered six-tick cycle.

Resolve water, oil and wood contacts before moving a grid flame. Keep it
at its source on its first heat pass and for the first 30 ticks while it
touches unburned wood. Otherwise it has a 1-in-6 chance per tick to move
one cell through air. Choose straight up half the time and either upper
diagonal a quarter of the time each. Try the other upward paths before
sliding sideways under a ceiling. Use the same sealed corners as smoke.
Mark the destination visited so the flame ages and reacts only once.
Embers stay fixed and burning prop pixels remain part of their masks.

Direct ignition, heat and blasts mark oil with a stationary fuse. At the next
tick, collect all fuses in world row order, left to right, before resolving
any. Each radius-four blast removes rock and sand, ignites air and wood,
and arms more oil for the following tick. The fuse byte deduplicates hits
and travels in the grid snapshot. Even a full room fits the existing
one-entry-per-cell scratch queue.

In a 120-tick burn across all 60 tiles, filtering the wood checks reduced
mean CPU time from about 1.03 to 0.96 ms per tick. A 12-tile propagation
budget slowed the same run to about 1.13 ms per tick and kept wood active
for longer.

Lobby slots start without a character. Host Lua can request and inspect
terrain before placing a character, move it between grids or remove it while
the slot stays connected. The default game chooses a position on first input
and handles the R key through a numbered custom action. Neutral characters
still simulate movement and configured contact damage. A disconnected avatar leaves on
the next sealed tick. Each active player
has a dynamic Box2D body with rotation locked and a single frictionless
6 × 10 rounded box. The hood, cloak, staff and extended boot are visual details.
The rounded feet help the player ride over steps. The sides slide along walls
without turning horizontal input into a brake on a fall. The character
collision mask accepts terrain and foreground props. Players pass through
one another and can still target each other with kicks. Check the rounded
box against each occupied cell of a proposed foreground prop. Reject the
placement on overlap. Rock, wood and sand brushes skip just the occupied cells.

Falling grains and airborne sand collide with the same rounded box. When a
player moves or leaves, recheck the previous footprint on the next grid
sweep so unsupported grains fall. After the solve, displace loose grains
covered by the new pose. A fast player can overtake a grain by several
cells. Search through that player's interior for air, stopping at walls,
other players and both prop layers. Leave supported sand in place so
walking over a dune cannot dig into it. Liquids still pass through players
for swimming.

Apply a force through the center of mass to approach a walking speed of 24
sixteenths of a cell per tick relative to the surface underfoot. Limit the
change to 12 per tick, or 4 when already moving faster than walking speed
so a shove carries the player. When standing still on a moving prop, use
a horizontal Box2D mover joint for one tick. This lets the player follow
the prop as water or friction slows it during the solve. Include the speed
from rotation at the feet. Keep walking forces on the player alone so
walking into a raised edge can still push the prop.

Gravity adds 4 per tick up to 88. A jump applies an impulse for an upward
speed of 61. A small upward force helps the leading foot climb sand.
Skip this extra lift when sand covers the head so walking cannot push
a buried player up through the pile.
Read support from upward contact normals after the solve. Recheck support
after terrain and prop edits before applying movement. A dry landing
requires a hard contact underfoot and an incoming downward speed of at
least 84 sixteenths per tick to qualify for a fall event. A jump rises about 32 cells.
A drop from rest at 1.5 times that height reaches about 79 sixteenths
per tick, leaving room for rounding and the timing of contact detection.
Keep the solver's full precision between ticks. Publish position and both
velocity components in sixteenths of a cell and sixteenths per tick.

**Damage events.** The host selects [sources and handlers](../LUA.md#damage-events)
for each game. A grid borrows its sink for the tick, including after a split.
The host tracks separate source masks for players and props. A category with
no handlers has an empty mask. For player-only impacts the solver skips strikes
against walls and other props. It reduces contacts before dispatch and keeps
the local pixel with each strike. Dispatch
runs synchronously so a handler can veto a cut before fracture invalidates the
mask. Delaying hits until the next frame would lose that identity. During the
call Lua can update its own state and launch particles. All callbacks in the
tick see pending writes. The host commits private state and the public replica
once all grids succeed, before computing the replay digest. The next gameplay pass
handles structural commands without reentering the solver.

Resolve slot, group and category rules by array index. Binary search the sorted
overrides only for scripted instances. Chains with only native carving avoid
Lua calls and table allocation. Each custom blast or fire response can run once
per affected pixel. Explicit editing brushes bypass damage rules.

The [default game](../demos/default/damage.lua) stores a table per slot in
a public topic such as `damage.2`. It holds damage capped at 101 and ticks until
respawn. A total above 100 marks the character for removal at the next tick.
The host spawns a fresh character at the starting tank after 180 ticks and
clears the damage total. It waits for space if the tank is obstructed. The
local HUD uses the replica to show the countdown. Lua also chooses which hits
launch a blood drop. Checkpoints store each velocity component in one byte,
offset by 128 to cover −128 through 127 cells per tick. The particle queue
counts each successful launch as added mass and an airborne unit.

At the final rounded pose, contact with a flame or ember sets the player's
burning flag. Water or blood clears it even during simultaneous heat contact.
While the flag stays set, report one burn per tick if enabled. Give each burning
player one 1-in-50 chance per tick to ignite a touching wood, foreground prop
or oil pixel. Sample by seed, tick and slot so a large area of contact cannot
increase the odds. Collect targets before applying ignitions so slot order
cannot relay heat through a shared surface. The viewer draws sparks from the
flag and displayed tick, with no particle storage or additional network data.

Blood shares water's physical rules. Pressure, buoyancy and displacement
treat both colors as one liquid. When a prop pushes oil through a mixed
pool, move only the water and blood units that the oil displaces. Preserve
the other units along the pressure path in their original cells.

**Script scheduling.** Each Lua `timer.work_slice` work set has 64 stable job IDs. Repeated requests
set the same bit. A fixed budget selects a circular slice of the ready IDs,
then visits the selection in ascending order. The starting rank is the round
times the budget modulo the ready count. A stable set gets equal service.
Deriving the schedule from the tick and current grid keeps it reproducible
across machines and checkpoint restores without a persistent queue.

Every second tick after the particle pass, consider neighboring liquids of
equal density. Each pair belongs to the tile of its left or upper cell.
Check material counts within that tile and across its right and bottom edges
to find candidates. Freeze the ready set and visit every eligible tile in ascending order.

Pair neighbors horizontally or vertically with even or odd starting positions.
These four phases visit every edge of a continuously scheduled tile once per
round. The seed and round vary the order. Each pair gets a one-in-four
chance to exchange its two material bytes. Disjoint pairs let each unit move
at most once per pass. They also prevent the direction of the scan from
favoring one side of the pool when several units want the same destination.
Every eligible tile gets four passes every eight ticks.

Record direct hits from airborne drops and from the striking pixels of
sweeping props before the solver displaces a connected patch of liquid.
Flag a row when blood enters a cell or a new rock or wood wall touches
blood on that row. At the end of the tick, check the four neighbors of each
blood pixel in every flagged row of active tiles. Settled pools stay idle.
Skip previously stained centers and failed private art allocations.
Each stamp covers the hit pixel and a speckled fringe up to three pixels away.
Sample noise at each target pixel in world coordinates for walls or original
local coordinates for props. Overlapping hits keep the same irregular edge.
Stains travel with wall and prop art in checkpoints and stay outside the digest.

**Row masks and scan costs.** The material byte remains authoritative.
Each world derives five separate arrays of 64-bit row masks for fixed solids,
grains, water including blood, oil and timed cells. The solver shares the
first two arrays and keeps its last solved collision rows separately. Grid
edits update the masks immediately. Restore and window relocation rebuild
them from the bytes. A reduction over each 64-byte row handles uniform air
and rock without per-cell bookkeeping. GCC 16.2 vectorizes that loop at
`-O2`.

Collect eligible tile columns in sweep order once per 64-row band. A unit
entering a previously empty tile is already marked for this pass. Within a
row, check openings below grains, then exclude water for falling water and
both liquids for falling oil. Shift the openings one column each way to
include diagonals and check the two seams explicitly. Use the same masks
on the current row for lateral flow. Keep the full connected supply search.
Only a solid ceiling can start a pressure search, including a sleeping tile
or a foreground prop. Visit candidates in order and check live material,
coverage and reservations before acting. The full scan bypasses the filters.

Separating row metadata from tile summaries alone barely changed the room
timings. Using the masks to select individual candidates reduced cell visits
in the split trace from 298.5 million to 28.5 million. A byte count per row
for timed cells saved 403,200 bytes but cost more scanning in the brush
trace. With all five masks, a world grows by 1,252,800 bytes and a solver
shrinks by 921,600 bytes. The masks require no per-tick allocations and add
no checkpoint or wire fields.

Median p95 tick times over three alternating runs against `d87b5f3` on
CPU 4 of an i7-12800H, GCC 16.2.0, `-O2 -g`. The first six rows use CPU
time from `make bench-room`. The last two use elapsed time from
`--regions shared` and `--regions split` with `--headless --ticks 840`.

| Scene | Before (ms) | After (ms) |
|---|---:|---:|
| Five brushes, tile scan | 1.351 | 0.884 |
| Five brushes, full reference scan | 9.503 | 9.726 |
| 49 boxes in water | 4.065 | 3.156 |
| 192 boxes in water | 11.543 | 8.757 |
| 49 boxes in oil | 9.245 | 6.028 |
| 192 boxes in oil | 33.918 | 23.045 |
| Five players together | 0.848 | 0.609 |
| Five players apart | 3.894 | 2.609 |

The room matched the full scan each tick. All four pools and both region
traces retained their final digests. The large oil burst still exceeded
16.67 ms on 21–26 of 180 ticks. These local measurements include the
displacement changes described below.

**Earlier liquid scan experiment.** The first row counters skipped empty
spans and blocked homogeneous water rows, including diagonal paths across
tile seams.

On CPU 3 of an i7-12800H with GCC 16.2.0 and `-O2 -g`, three alternating
runs of `make bench-room` gave median p50/p95/p99 tick costs of
1.541/2.007/2.080 ms before these changes and 1.188/1.583/1.635 ms after.
The following headless trials include an open solver with no props. Each
entry is the median of three mean CPU times over 160 ticks with seed 1.
The settled cases used 32 warm-up ticks and filled the bottom 192 rows.
The moving case started at tick zero with a 447 × 184 block at (97, 40),
blood left of column 320 and water to its right.

| Scene | Tick before (ms) | Tick after (ms) | Mixing before (µs) | Mixing after (µs) |
|---|---:|---:|---:|---:|
| Settled blood | 3.392 | 0.093 | 173.33 | 0.36 |
| Settled checkerboard of blood and water | 4.602 | 0.128 | 281.84 | 27.63 |
| Falling block | 1.749 | 1.433 | 65.29 | 7.28 |

The settled cases benefited most from skipping blocked rows. These trials
used a six-tile mixing budget per pass.

Water supports the bottom six cells of a player at rest. Before the solve,
measure the vertical overlap of each row with water at three or more of
the six column centers. Apply a force toward the target depth with a speed
limit of 24 subcells per tick. Allow a jump within 24 subcells of the target
depth so a player can jump as the gate drains. A jump keeps its upward
impulse. The HUD shows SWIM for an unsupported player immersed by at least
three cells. Diving disables buoyancy until released. Flight counters gravity
and steers toward 24 subcells per tick on each requested axis. Contacts and
configured heat events still apply. With no direction held, the player hovers.

The canonical 64-bit diagnostic digest folds the rules fingerprint, seed,
tick, tile hashes in row-major tile order and players in slot order. Each tile
hash consumes little-endian eight-byte words. Presentation and network queues
are private.

**Tile boundary experiment.** A 120 × 60 water block centered on a 640-cell
floor at y = 320 formed vertical faces at x = 256 and 384 in the four-phase
tile scan. After 800 ticks column depths ranged from 0 to 50. Scanning whole
rows removed the seams, but alternating one-cell sideways moves still left
a mound. With connected-row flow, depths reached 11–12 by tick 410 and all
7,200 cells survived. The regression tests translate the same pile across
tile corners and compare every cell on every tick.

Noita uses bottom-up updates, density swaps and a checkerboard schedule for
parallel workers. The Powder Toy searches for liquid outlets beyond immediate
neighbors. Pixelfall uses one worker and can follow a connected row across
multiple tiles. A future parallel scheduler must account for that dependency.
[Petri Purho interview](https://80.lv/articles/noita-a-game-based-on-falling-sand-simulation)
and [The Powder Toy movement code](https://github.com/The-Powder-Toy/The-Powder-Toy/blob/master/src/simulation/Simulation.cpp#L3048-L3093).

#### Gate trace

Run `make test-unit` to reproduce [the gate test](../tests/gate.c) with seed
57017. All five slots hold dive to stand on the gate at tick 1. P1 and P2 cut opposite
ends at tick 2. The test compares the following observations and all player
fields on every tick through 250 across the host, peer and file replay.

| Tick | Observation |
|---|---|
| 2 | The first exposed cell from the left on the gate's top row is (260, 507). All five players remain on the uncut wood. |
| 11 | Water first crosses below the original gate at (275, 516). |
| 161 | Water in the fall area (250 ≤ x < 390, 516 ≤ y < 697) first peaks at 5,782 cells. |
| 250 | 168 of the original 174 hearth embers remain. The players are still grounded and unharmed. |

#### Beam trace

`--beam` adds a 104 × 10 wooden mask on two six-cell rock supports over the
full right tank. Use [the run instructions](../README.md#break-a-burning-beam)
for interactive play or the read-only `--beam-test` script. [The test](../tests/beam.c)
compares host and peer views, component IDs and local masks, tracks matter on
every tick and checks the recording through tick 360. Seed 57017 gives these
observations.

| Tick | Observation |
|---|---|
| 2, 11 | Two cuts open the center gate. Water reaches (275, 516). |
| 75 | P1 lights 49 local pixels on the right beam. |
| 80 | The off-center cut leaves ID 1 with 410 pixels and ID 2 with 320. |
| 81 | Three more pixels catch in the cut mask, bringing the total to 61. |
| 92 | Both supports are erased while the fragments rotate in opposite directions. |
| 103 | The first water leaves the grid for a particle. The left mask is still burning. |
| 225 | All 13 water particles have landed. |
| 360 | The left side still burns, with 84 and 7 pixels in its two pieces. The right fragment retains 317 pixels. |

**Interactive props.** Lua publishes [prop definitions](../src/prop.h) with
separate images for the material silhouette and the surface. The demo
maps brush sizes to placement IDs in Lua. The server and the placement
preview sample the silhouette at local cell centers. The host checks the
chosen layer, the occupied cells and player positions in frame order. A
clipped or occupied placement consumes the action without adding matter.
The map generator uses the same definitions to prepare detached pieces.

The [demo definitions](../demos/default/props.lua) include solid beams and boxes,
open hulls and tapered containers. All use the same solver path. A piece
owns its original width × height mask, material, attachment rules and any
timer or reservoir. Definitions and temporary images may expire after
placement. The [rigid solver](../src/rigid.c) uses merged rectangles for
arbitrary silhouettes and a continuous circular collider for rolling
pieces. On fracture it builds each child's collider from surviving cells.
It allocates all children before replacing the parent. Compaction preserves
ID order. The principal fragment inherits any script identity and timer.

**Timed blasts.** A fuse advances on active ticks, including placement.
The demo's 180-tick rolling shell combines rock, a circular collider,
initial spin and resistance to cuts and impacts. These choices are
independent. The crater clears terrain and samples fuel for ignition in a
four-cell rim. For props with blast events enabled, visit overlapping pieces
in ID order and test each occupied pixel center once in local row order.
This avoids double hits from inverse sampling on rotated edges. A wider reach governs player and body impulses,
loose surface material and airborne drops. Defaults are 28 and 80 cells
respectively. The host activates every tile within reach before the final
fuse tick. Checkpoints preserve both distances and remaining ticks.

Once per simulated second, the pre-solve compaction pass removes all enabled
pieces with one to three surviving pixels, in ascending piece ID order.
Removal clears any grips and counts the mask and any remaining reservoir contents
as removed material. The pass rebuilds coverage from the surviving pieces.

**Rooted props.** Pivot and rooting are separate options. The demo fir
uses both bottom-center placement and a rooted bottom row. Firs
range from 15 × 35 to 25 × 80 cells and always occupy the background.
Sample the indexed fir image at local cell centers. Every opaque pixel,
including the needles, starts as wood. Painting changes only its color.
Each original bottom-row pixel pins the component containing it to the
room. Since fragments keep their original coordinates, a component's
occupied bounds tell us whether it still reaches that row. This avoids
storing a second set of coordinates or creating a joint per root.
Use a static body for each rooted component. Kicks can chip it, but it
cannot be grabbed. Cutting or burning the last connection creates a
dynamic body at the same pose. Landing cannot reattach a free piece.

**Containers.** Templates specify a fixed liquid or a seeded choice and
either a fixed volume or a fill per occupied pixel. For player-spawned
demo barrels, the barrel rule seed, spawn
tick and piece ID select water, oil or blood. For map barrels, use the map
seed and world anchor so contents are independent of discovery order.
Count ten liquid units per occupied pixel at placement. The
reservoir contributes to material accounting without changing the wood
collider or buoyancy. Divide the remaining units by surviving area in
first-pixel order, carrying fractional remainders to the next fragment.
Removing the last pixel removes that fragment's remaining contents.
The digest and checkpoints include the liquid, 16-bit volume and original
footprint. A missing pixel can leak only if it belonged to that footprint.
The checkpoint also stores the initial capacity to validate the volume.

After the particle pass, visit each enabled, damaged piece with liquid remaining
in stable ID order. Each missing pixel along a cut edge
gets an independent one-in-six chance to drip at its current world position.
Ignore the original tapered margins and gaps far from surviving wood.
Allow up to three units per piece per visit. A full notch can push through
up to three matching liquid cells upward or sideways to reach air. Keep
blocked units in the reservoir. A trial with only direct writes to air
left a punctured lid plugged after one drop.

In three alternating runs pinned to CPU 6 on an i7-12800H with GCC
`-O2 -g`, the median p50 for 320 resting barrels was 1.080 ms/tick before
adding contents and 1.079 ms/tick after. Puncturing one side pixel on
all 320 barrels gave 1.230 ms/tick with the original two units per pixel,
including the released liquid.
Run `make bench-textures` to repeat these scenes.

After repairing masks, resolve releases before new grabs in slot order.
A piece has one holder. The grab stores its stable ID and a local pixel.
Fracture transfers the grip to that pixel's component. Removing the pixel
releases it. Each tick a damped impulse at the anchor drives it toward the
cursor with a target speed capped at 32 m/s. While dragging a prop, limit
the target to 16 m/s above the anchor's current speed. The half-strength
impulse then adds at most 8 m/s from rest, keeping a short bump safe even
when collision detection delays the contact until the next tick. Accounting
for rotational inertia lets off-center pulls turn the piece. Release uses
the full 32 m/s target limit, keeps the momentum and includes any final
pointer motion. The grab and release are numbered actions so a quick
flick survives even between two display frames. The
intermediate drag target uses ordinary held samples and expires on silence.
Jump, flight, dig, cut, kick and custom taps can interrupt a drag for one tick. If the anchor
survives, the host resumes dragging toward the last drag target while it
waits for the next sample. A cut elsewhere cannot redirect the grip.
Retries update movement without reapplying the action.
Players in the same solver use the same drag and toss controls. Each player can
have one holder, and a player cannot grab their own holder. Slot order resolves
simultaneous grabs. The drag impulse runs after motor forces are calculated so
the held player's movement controls do not cancel it. A character grip ends when Lua moves or removes either character or when
the two players move into separate solvers.
The digest and local solver save include active grips. [Prop tests](../tests/props.c)
exercise the same commands through host, peer, restore and replay.

After repairing prop masks, apply kicks in player-slot order from each
player's position at the start of the tick. Fresh characters face right and
keep their facing until the next horizontal input. A kick uses that tick's
horizontal input if present, or the stored facing otherwise. First check the
kicker's leading column for overlapping players whose centers are level with
or ahead of the kicker along the horizontal axis. Then scan up to seven cells
to that side from three rows below the feet to nine rows above, nearest
column first and bottom to top within each column. Rock and grid wood block
their row, and reach below the feet requires a clear path down the column.
The first prop or other player in the scan takes the hit. Props win ties
within one cell, then players in slot order. Even with kick events disabled,
a player receives a center impulse adding 32 m/s sideways and 14 m/s upward. Queue
these impulses until after movement forces so simultaneous kicks use the
same starting poses. Apply a center impulse to loose props on either layer.
Size it to add 14 m/s sideways and 6 m/s upward to the default 6 × 6 box
and cap the speed gain for small fragments. A sample derived
from the seed, tick, piece ID and player slot adds a small spin in either
direction, scaled down for larger props. If a handler requests carving,
remove the struck pixel and rebuild the mask immediately so later kicks
see the cut.

A kick that misses players and props can launch up to three exposed grains
or drops of liquid at one cell per tick upward. Open surfaces also get one
cell per tick outward when the next column has room for the diagonal step.
Sand with air only on the player's side launches straight up from that face.
The viewer extends the player's boot for eight verified ticks after a kick,
including when the kick hits air.

**Projectiles.** Lua can bind separate ordinary and incendiary projectiles.
The demo uses two 9 × 3 arrows with attachment enabled and a speed of
12 cells per tick. Launch shots in player-slot order from the player's
center toward the pointer. Apply up to 1.5 degrees of spread
from a sample keyed by the arrow rule seed, tick and player slot. A Box2D body without
fixtures advances each tip under the same gravity as props. After movement, sweep the
tip segments against the new player poses and masks in stored order. Check
every entered cell, advancing diagonally at exact corners. Terrain and sand
take priority, followed by foreground props and then players in slot order.
Each shot stops on its first hit, at the edge of the active area, or at a closed
solver edge. Only a hit creates a prop on the configured layer.

An attached projectile lodged in a grid pixel has a static body. A write that replaces that
pixel releases the arrow, even when another grain fills the same cell in the
same tick. Burning arrows ignite flammable cells and background props along
their path. On a foreground prop they ignite the struck wood or its neighbors if a handler
carves it. Both kinds can report arrow hits. The demo counts regular hits
and lets the heat pass handle burning arrows. Sample the
sprite at the angle of the velocity and keep the angle at impact when creating
the landed prop. The solver checkpoint carries flights and attachments. Views
send flight art in the existing color plane and use the background mask for
landed arrows. The viewer emits decorative embers from the displayed flame
texels and fades them using its own clock. The simulation, checkpoints and view
stream carry no trail particles.

**Impact damage.** A hard Box2D hit requires a new contact point, a closing
speed of at least 12 m/s along the normal and a positive normal impulse.
Check closing speed again with this tick's grip impulses removed from
both contact points, including their rotation. This prevents pressure
from chipping a held prop even when rebuilding terrain creates a fresh
contact. On each piece, keep the strongest qualifying impulse for
each player and one for all other contacts. Break ties in solver order.
Target the nearest occupied local pixel, breaking distance ties in row-major
order. For a prop to hurt a player, its striking point must itself be moving
at least 12 m/s toward the player along the normal, including spin.
This keeps a jump into a stationary or sideways-moving beam safe.
A hard landing can trigger an impact on the supporting prop.
Use continuous collision detection for fast players and fast or spinning
foreground props near them. Two fast bodies can cross before a sweep
against the other body's final position. If their bounds can meet, split
the fixed tick into up to 16 shorter solver steps according to relative
speed. Refresh contacts and forces each time, apply impulses only once
and keep the strongest strike per target across the entire tick.

Resolve all strikes after the solve. Apply requested cuts once per pixel, rebuild
damaged masks, refresh the contact digest and recheck support. Restoring a
checkpoint reads contacts without applying damage again.

**Background props.** Bit 5 of the controls byte requests the background
layer for props that allow a choice. Each piece keeps its layer through
fracture, hashing and checkpoints.
Background fixtures accept only the terrain category in Box2D. They share
the existing wall and supported sand geometry. Stamp foreground pieces first,
then background pieces, each in ID order. This gives each cell one owner for
drawing, picking and sand collision without a second room-sized collision
map. Liquids, liquid particles and players ignore background samples. Only
the foreground prefix of the coverage list contributes to buoyancy and
liquid displacement. A rising background prop still sweeps for sand cargo.

The buffered view uses four bitmaps to mark grabbable pixels, airborne
drops and visible props on each layer. The foreground bitmap distinguishes
a prop from painted grid wood when previewing a background placement.
A background pixel leaves the air or water in the grid so the viewer can
tint the prop and preserve the waterline. Inline values 512 and 513
identify bare wood and bare rock respectively. The compositor uses 513
for transparent background rock pixels even when the image has a shared ID.
Water allows grabbing through it. Oil hides the prop and blocks grabs.
Grab mode skips grid wood, rooted pieces and props already held.
Placement previews hatch occupied cells inside the proposed mask, ignoring
drops drawn over air and leaving the hollow portion of a boat clear. Both
cues use the displayed tick. The host checks the actual placement or grab
again when sealing the input.

**Textures.** Noita's public [pixel scene guide](https://noita.wiki.gg/wiki/Modding%3A_Making_a_custom_environment)
describes separate material and visual files. Its
[physics image component](https://noita.wiki.gg/wiki/Documentation%3A_PhysicsImageShapeComponent)
also exposes an image and a material. Pixelfall keeps a prop's physical
components and material mask separate from its numeric texture ID. The host
determines the physical silhouette when it creates the prop. Changing a
prop's image leaves its shape and solver state intact.

[Lua canvases](../LUA.md#editable-canvases) hold straight-alpha RGBA edits in
one Lua-owned allocation. Quantizing only at indexed export preserves soft
edges through multiple edits and keeps mutable pixels outside the asset store,
replay and wire formats. [Native filters](../src/game_canvas_fx.c) batch
work by rectangle. Blur slides alpha-weighted sums over rows and columns so
the full-image cost stays linear in pixel count as the radius grows. A ring
of at most `radius + 1` output rows delays overwriting each input row until
its last contribution has been subtracted from the column sums.
The [viewer](../src/view_image.c) retains each displayed source while its SDL
texture is cached. A canvas revision skips unchanged uploads. Pruning after
presentation releases sources absent for a frame without flushing queued
draws.

The host [asset store](../src/game_assets.c) grows an array of reusable slots for
[images and prop definitions](../LUA.md#assets-and-props). Lua gets typed
userdata containing the store, slot and 64-bit generation. The free list
reuses a slot in constant time. A generation at its maximum retires that
slot. An optional name owns a separate reference. Unpublishing it allows
immediate rebinding while existing handles still denote the old version.
Explicit release and finalization both invalidate the handle. Each
definition owns immutable image and mask references. Refcounts change at
ownership boundaries, outside the pixel loops.

Use the [shared catalog](../src/texture.c) for detailed, recurring art.
It holds up to 4,096 images of at most 65,536 indexed pixels each. The
[demo](../demos/default/assets/init.lua) loads seven PNG files in `game.on_role` and
generates grain, sky and explosion frames in `game.on_world`.
[PNG decoding](../src/game_image.c) walks relative to the open game
directory without following symbolic links. Each read owns its RGBA scratch
in Lua. Indexed reads compact it to palette indices in place. Standalone reads use
byte grid dimensions so a game can crop a sprite sheet. Loading directly
into an image checks the 16-bit dimensions before decoding. Private and
map images use native-sized offsets. Shared images also require every
offset to fit the low 16 bits of a `Texel`.
Automatic 16-bit IDs identify immutable shared images on the wire.
The host binds backdrop tiles, avatar, spray stencil and animation frames
explicitly. The host publishes the presentation parameters and compiled
[placements](../demos/default/tools.lua) to viewers. Both preview and placement
use the same pivot, dimensions, layer policy and mask for the selected ID.
Only host physics has access to the complete definition.
Startup removal reserves the image ID for the session. Placements, roles and
shared images freeze before generation. Binding a prop with a private preview
mask publishes a shared copy during setup. If the source exceeds the
catalog pixel range, sample the mask at prop dimensions and retain the
original source for any tiled art. Other private images use
[reusable IDs within a view](#texture-delivery) or inline ink.

The catalog uses direct ID lookup for drawing and a hash table of names
for registration, lookup and removal. Each ID set has an 8 KiB bitmap and
a 128-byte index of nonempty words. The network pump can skip empty ranges
even when the only pending ID is 65,535. Each catalog derives a 256-entry
table of valid bytes from the palette for incoming images.

A 32-bit `Texel` holds the image ID in the high half and a row-major source
offset in the low half. ID zero carries inline ink, including dynamic art,
stains, arrows, flashes and loading stripes. Bit 9 marks bare prop material
where coverage matters. The map generator copies the house skin onto its
wooden cells. Erasing a cell or burning its wood clears the ink. Rebuilding
the wall cannot bring back a window.

A placed prop owns its physical mask and either a shared ID or one byte per
cell of baked art. Copy equal-size art directly. Otherwise tile or scale at
placement. Fragments, sleeping pieces and checkpoints retain the pixels,
so queued and delayed views never need to resolve a recycled handle. The
compositor samples paint first. A private image with 64–2,048 pixels can
occupy one [skin slot](../src/skin.h) in the snapshot. The compositor
probes until it finds identical art, an empty slot or the end of a full
turn through the cache. A smaller image or a miss in a full cache uses
inline ink. No lookup touches the Lua store during rendering.

The [demo](../demos/default/assets/flash.lua) builds 15 explosion frames of 97 × 97
pixels. All solvers share the same images in the host catalog. The host clips
each frame to the view, holding it for two ticks. Bit 8 of an inline texel
marks ordinary paint drawn over any material. Sending the final pixels with
the view lets clients see even the first two-tick frame without waiting for a
separate image transfer. This effect stays outside checkpoints and hashes.

Use `rigid_set_texture` to assign an image by piece ID. Prop images use
nearest-neighbor sampling at the local cell center or repeat in tile mode. Pending IDs use one pixel per original mask cell. The
original coordinates survive rotation and fracture. Each solver caches the
source offsets for up to 64 combinations of source size, target size and
sampling mode.
Pieces and fragments with matching dimensions share the table. Further
combinations compute offsets directly. The cache stays outside saves and
simulation hashes. A clean prop with shared art allocates no private image.
Spray and Paint write inline ink to walls. The first
paint or stain on a prop allocates one byte per pixel of its occupied
bounds. Zero inherits the base image. When a piece splits, copy only the
surviving overrides into each child's cropped bounds. A child without edits
needs no override plane. Quenching a flame reveals the original paint.

The Paint brush uses the same surfaces. A numbered press starts a fresh stroke.
Held samples and a numbered release after movement connect to the previous
brush position in the same slot. Leaving the room ends a stroke at the last
in-room point. Testing the squared distance to that segment gives a continuous
stroke with round ends, even for a quick flick. Bound each row
using the Manhattan length as an upper bound on the segment length. Trim both
ends with the exact squared distance test. Convexity guarantees that every
pixel between them is covered. Split each span at tile boundaries to reuse
the loading state and wall page across the span. The host keeps the previous
position in the completed frame. Local saves retain the same frame so a host can resume a
stroke and immediately publish a checkpoint.

Each delayed view composites walls and props into one grid of texture
references and ink. The [art grid](../src/art.h) reserves a bounded pool of
16 KiB pages. Plain and loading tiles share two read-only pages per grid.
The first edit copies a shared page into a private slot. Replacing a tile
with a shared page returns its slot to the pool. The grid can hold a fully
painted room without heap allocation during a tick. Initialization touches
only the slot map and shared pages. Copies of the whole grid stop at the
highest allocated slot.

Each slot in the ring remembers which tiles need a
fresh copy of the grid and wall art.
Accumulate material writes and cosmetic changes for all slots, even for
paint on sleeping tiles. A slot also remembers the tiles where it last drew
props or drops. Restore those tiles and clear their hit masks before drawing
the new overlay. This removes old silhouettes without touching earlier
verified views. Headless sessions publish only the verified frame for input
confirmation and checkpoints.

The local checkpoint includes the material and wall rows, plus each prop's
instance ID, components, baked art, shared texture reference and private paint.
The image manifest records the name, original ID and content fingerprint of
each referenced shared image. Before committing a restored solver, check the
gameplay rules and translate those IDs to the new catalog. Reject missing
or changed dependencies. Session checkpoints also retain lobby membership,
active zones, the last zone and timer IDs, pending script events, all public
topics and the explicit [game state](../LUA.md#script-state). The host
swaps the staged and committed byte buffers after a successful tick.
The checkpoint stores the byte count in an unsigned 32-bit field. Capture and restore require drained
client inputs and Lua timers. A fresh restore replaces the
startup terrain and its events.
The game reconstructs any long-lived Lua objects from these bytes.
The existing slot order decides overlapping edits. Simulation hashes exclude
art, so replica tests also compare references and paint directly. Collision,
heat and buoyancy use the material grid and surviving masks.

**Earlier texture measurements.** Run `make bench-textures` for the five-player
headless workloads. On an i7-12800H with GCC `-O2 -g`, the median of three
alternating runs pinned to the same CPU gave the following p50 host times.
Each run measures 240 ticks after 60 warm-up ticks. Times include simulation,
verification and view publication. The baseline used two view color grids,
fixed 2,048-byte prop images and rectangular brush scans.

| Workload | Before, ms/tick | After, ms/tick |
| --- | ---: | ---: |
| Short strokes on rock | 0.069 | 0.062 |
| Diagonal strokes across the room | 0.757 | 0.152 |
| 320 resting barrels | 1.031 | 1.023 |
| Five stamps per tick over those barrels | 1.031 | 1.025 |

In that experiment the three delayed views saved 720 KiB per session.
The 320 live barrels used 655,360 palette bytes before sharing, excluding
unused capacity. They shared 120 bytes when fresh, owned 38,400 after all
received ink, and retained zero after removal. These figures exclude masks, metadata and allocator overhead.
Sampling the original barrel sprite on every draw took about 1.14 ms/tick
in a trial, which motivated sharing the pre-scaled image.

For the stamped barrels the raw checkpoint fell from 2,930,008 to 1,451,296
bytes, including savings from sizing the material masks and omitting empty
wall tiles. Zstandard already compressed most of the padding. Both transfers
were about 131 kB. The benchmark restores each scene in a second session and
compares cells, wall references, overlay and live paint bytes. A separate
workload runs 80 cycles across all 16 sizes. Each cycle spawns five matching
barrels, sprays them and cuts them away. It checks that the count of private
paint planes goes from zero to five to zero.

**Large room measurements.** The 3,200 × 1,152 world uses 256-cell blocks
to track writes to the visited and swept path arrays. Clear touched blocks
before reusing the arrays. Test each band of 64 rows for relevant material on
entry so earlier writes are visible to later scans. Keep the flood queue
uninitialized until use. During the prop sweep it holds pairs of cell positions
and impact codes, with a single bit per cell for duplicate suppression and
cancellation. Each impacted liquid cell requires a distinct air cell above it,
so the pairs fit in the existing queue.

These are medians of three alternating runs of `build/textures` before and
after the changes on CPU 6 of an i7-12800H with GCC 16.2.0 and `-O2 -g`.
The benchmark still publishes complete views. Linux `perf stat` counted
user-mode cycles and instructions over all eight scenes, including setup
and checkpoint verification. Peak resident memory comes from separate
runs of the same binary with host and joining peer in one process.

| Measurement | Before | After |
| --- | ---: | ---: |
| Cycles per instruction | 0.406 | 0.222 |
| Total cycles, billions | 25.32 | 10.29 |
| Peak resident memory, KiB | 159,208 | 117,104 |
| Five diagonal strokes, p50 ms/tick | 1.196 | 0.118 |
| 320 sprayed barrels, p50 ms/tick | 3.180 | 1.574 |
| 320 leaking barrels, p50 ms/tick | 3.338 | 1.769 |
| Sprayed barrel checkpoint, bytes before Zstandard | 6,101,757 | 2,634,437 |

The compressed sprayed barrel checkpoint changed only slightly, from about
203 kB to 201 kB. All eight scene digests matched the earlier build. In
`make bench-room`, the four peers' aggregate command payload changed from
0.422 to 0.259 Mbit/s over the same 600 frames, including redundant frames
and excluding repairs, startup and transport headers.

**Coupling.** The Nix build pins Box2D C 3.2.0 at
`178495ba35695aefe9c321e569d2277f06db3b90` with scalar single precision,
fast math and contraction disabled. The adapter uses one serial solver,
16 cells per metre, prop gravity of 24 m/s² and at least four substeps per
1/60 second. The grid uses the previous pose for picking. Circular erasure
also tests projected local centers so rotation cannot hide pixels between
samples. Edits clear each local pixel at most once.

The same ignition chance applies between the grid and props and between
touching bodies. Sample shared edges in world space. Within a body, use
the piece ID, local pixel index and local direction so rotation cannot
change the spread. A moving mask that sweeps directly through a hot cell
still picks up its fire immediately.
Spread precedes timer updates so fresh pixels cannot propagate immediately.
Water quenches exposed pixels before spread and again after displacement.
After this second quench, burning mask pixels that have aged at least twice
can ignite adjacent grid wood and always arm adjacent oil. Use the final pose so a
wet landing can prevent ignition. The grid's heat pass has already finished,
so the new flames and fuses wait for the next tick. A checkpoint taken here
retains both the pending blast and any terrain refit caused by burning wood.
Rebuild coverage against the last solved rows on restore. If a rotating tip
overlapped wood that just ignited, that cell still belongs to the terrain
until the next tick.
Dry pixels expire after 60 ticks. Flood-fill in row-major
seed order using four neighbors. The largest rooted piece keeps its ID.
If none is rooted, the largest piece keeps it. The first seed wins ties.
Others get increasing IDs. Refit horizontal runs
extended down through complete rows, update mass and inertia, and sample the
parent's point velocity at each new center of mass.

Keep the original local coordinates for every fragment, including the
anchors and mask indices. Compute the occupied rectangle during fixture
creation. Rotate its center and extents to bound each raster pass, including
intermediate poses. This avoids scanning the empty margins of a small chip.
On CPU 6 with GCC 16.2.0 and `-O2 -g`, four 128 × 16 beams each cut into
sixteen 4 × 7 pieces took 3.215 ms per tick before this change and 0.674 ms
after it (median of five 400-tick trials). The rolling digests matched.

The repaired masks block the ordinary cell passes. Each terrain tile owns its
rectangles. Changes to rock or grid wood occupancy invalidate that tile and
neighbors within one cell, including corners. Replacing a support wakes its
contacts. Rebuild all dirty tiles in tile order before stepping, so even a
fast approach finds geometry.

Sand bears weight wherever a continuous column reaches rock, grid wood,
the room floor or a resting prop on either layer. After the cell passes,
propagate support from the fixed terrain upward across
tile seams using 64 columns per word. Each row combines fixed cells with
the intersection of sand and support below. Fit supported sand into the
same rectangles as terrain within reach of a prop. Bound reach by the
mask width plus height about the center of mass and one tick of maximum
travel, including a rounding margin. A fast tip and a broad impact obey
the same collision rule. Digging out the base wakes the supported prop.
Falling sheets and sand carried on moving masks stay mobile. Treating
every grain as terrain suspended props midair and pinned loaded boats.

Trace sand columns upward from the current prop masks. A terrain refit
can wake a stationary body, so test its speed including rotation at the
outer edge against the solver's sleep threshold. Give each supported
column the same negative Box2D collision group as its carrier. Other
props and players can stand on the sand while the carrier can lift it.
Split rectangles at group boundaries. A different prop can take over
the same column without changing the solid cells, so save and hash the
per-tile group fingerprint alongside the last solved rows.

If an impact starts a carrier moving during the solve, release its sand
before stamping the final masks. A prop pushing a shelf from below can
occupy cells the shelf just crossed. Count those cells when tracing a
continuous path back to the sand on the shelf's previous mask.

In five 240-tick trials on CPU 4 with GCC 16.2.0 and `-O2 -g`, median
tick time in the starting room with a beam over the pile went from
0.835 to 0.847 ms. With ten boxes and five simultaneous radius-nine sand
brushes active for the first 125 ticks, time went from 0.505 to 0.559 ms.
Building colliders for every grain took 0.773 ms and 6,660 builds per
trial. Limiting them to reachable, supported sand took 485 builds.

Sample water at the outer ends of each mask row. A blocked end takes the
other end's reading. Treat supported sand like a tank wall when sampling
the sides and underside so flooding a sand bed lifts the wood off it.
Oil supplies no lift. Include the space between runs
where the same piece has a floor below. This approximates displaced volume
from the current geometry, including after cuts. Limit lift by underside
support, allowing a one-cell wake. Two-thirds immersion balances unloaded
wood. Deduct supported sand and liquid in recesses from lift, using relative
weights of 15 for sand, 10 for water and 8 for oil. Exclude oil continuous
with an exterior oil layer. The horizontal moments of displaced volume and
load determine torque.

Near equilibrium, a one-row shift can change the measured draft by several
rows in a narrow tank. Estimate this uncertainty from underside width and
the space beside the waterline. Balance gravity within that tolerance when
water supports most of the underside. Also balance at an oil-water boundary
when exterior oil touches the top and water only partially covers the sides.
Damp motion at the surface and ignore torque within raster precision at rest.
Save and hash support and torque so changes wake sleeping pieces after restore.

Box2D handles continuous collision against solids. Sample intermediate poses
for loose matter, rounding position
to 1/256 cell and rotation components to 1/16,384, ties away from zero.
Inverse-map world cell centers into half-open local pixels. Keep static
terrain and pending fuses on overlap. The lowest piece ID wins contested
coverage. Coverage and the rendered overlay never add material.

Collect the first swept pixel that hits each exposed water or oil cell
before removing liquid. A submerged gap beneath another liquid layer cannot
launch spray. Measure the striking pixel's travel between poses, including
rotation. Below 1.25 cells per tick the material stays in the grid. Faster hits
launch from open sites near the impact, once per site. Vertical hits fan
out from the center of mass and glancing hits carry spray forward. The seed,
tick and contact position vary the transferred speed across a flat face.

Track which piece occupied each cell before the solve and which swept
through it. If a floor rises farther than its thickness, follow the swept
column back to the same piece. Lift a free stack of cargo by the rise
before resolving splashes, preserving vertical order. Leave confined
stacks to pressure. For a body surrounded by a single liquid, let that
liquid refill the wake so a submerged lift cannot pull up the whole pool.

After stamping all masks, move each remaining connected patch of covered
material to nearby air in one breadth-first search. Start on the advancing
face by excluding the previous footprint when leaving covered cells, except
for the surrounding liquid. This keeps even a one-cell floor from pushing
cargo through to its old position.
Preserve supported sand on numerical overlap. Relocate loose grains only
where they overlap final coverage. Fill submerged gaps and spread
along the surface before adding another layer. When pressure reaches air
through a second liquid, count the openings and cells of that liquid by
row. Assign displaced water to the lowest available cells and displaced
oil to the highest, breaking ties in queue order. This lets pressure raise
an oil layer while the water stays underneath it. Search through the pool
first, then around the moving mask if a pocket has no outlet. A sealed
cavity holds displaced material in the queue at zero velocity for retry.
Grid-to-grid transfers conserve mass without counting as ejections.

When many props enter a pool together, successive searches revisit the
same submerged cells. With fixed masks, the visit byte caches open liquid
class, whether all four neighbors are in bounds and closed faces seen from
the pool. Expand known neighbors in queue order until an unknown site or
layer exchange requires the general search. Layer exchanges update the
class. Inside a piece the cavity search can still cross its own closed
pixels. Sand checks background coverage and players separately. Clear these
bits between displacement and particle motion. During catch-up the
viewer returns to drawing, input and network service after a tick takes the
batch past one frame interval. Remaining ticks stay due.

Trace airborne droplets and grains in ID order across cell boundaries,
blocking a corner if either side is occupied. Deposit at
the last free cell and remove the particle. After three blocked attempts,
search the connected cavity breadth first in up, left, right, down order.
Rock, grid wood and rigid masks block this search. If a moving mask overtakes
a drop, look for an outlet along the struck face first. If that fails,
let the queued drop search through the interior of its own piece, including
cells it occupied last tick. A touching piece remains a barrier even where
both masks cover the same liquid pool. A full cavity retains the drop for
retry. New drops wait until the next tick. The per-tick ledger separates
additions, removals, conversions, ejections, landings and spill searches.
Movement and timer decrements are neutral. Masks hold up to 2,048 cells.
Checkpoints and placement manifests encode each extent in one byte,
so a prop can span up to 255 cells on either axis.
The prototype allows 16,384 airborne particles and 4,096 contact candidates
per piece. Exceeding these limits stops the session before publication.

**Continuation.** The digest also folds the solver state hash, ordered contact
manifolds and impulses per piece, mask IDs and revisions, coverage, queue
order, next IDs, body mappings, last solved terrain rows, dirty tiles and
ledger. Timing and process-local world slots are excluded.
[The restore test](../tests/rigid.c) saves a sleeping stack and
supported beam at tick 120 and saves again in mid-collapse at tick 145 with
droplets in flight and pending oil blasts. It compares at least 5,000 ticks
after each restore, including a later removal under the stack. The trusted
local save pairs the engine state with a Box2D snapshot. Restoring in place
preserves handles and solver history, including warm-start impulses, contacts
and sleeping islands. A late join receives a compressed local view at the
host's current tick. The replay header identifies the recorded scene.

**Local results.** In one build with `-O2 -g`, the same
`build/test-rigid` binary pinned with `taskset -c 6` and `taskset -c 14`
produced matching continuation traces. The 360-tick beam test logged 771
collider builds.

The headless `--beam-test` recording on CPU 4 matched playback
through tick 108,000. Playback started on CPU 12 and finished on CPU 6 of
the same machine. All 14 ejected units landed. Both runs logged three spill
searches and 813 collider builds. The script runs the interaction once, then
lets the scene settle. Physical two-machine qualification is still open.

#### Local input and presentation

Each process runs [local callbacks](../LUA.md#local-controls-and-drawing)
on the main thread. SDL supplies ordered events and a logical canvas with
two optional margins. The last presented camera transform remains valid
through a resize until the new crop arrives. Input, display and simulation
can run at different rates. Lua handles short clicks as events, queues taps
immediately and samples held movement on the input schedule. A game can
omit all three of controls, drawing and placement definitions. A replay
can draw and respond to local events while the recording supplies every
player sample.

[The demo](../demos/default/hud.lua) uses immediate drawing with SDL primitives.
This lets the same Lua modules lay out, hit test and render the palette
without maintaining a second widget tree in C. The demo opts into copies
of displayed poses, confirmed targets, pending local predictions and
metrics. Simpler overlays receive only the shared frame geometry and session
fields. A full-screen interface can skip the world pass entirely while the
viewer still updates the displayed camera for input. When rendering the
world, Lua can request pixel passes for masks, paint, tint and grips before
upload. C runs the loops over world pixels. Lua then draws overlays
and chooses when and where to draw the minimap. Build the frame lazily for
the first active drawing callback and cache both function tables per Lua VM.
Render functions borrow the active context only during their callback.
Grab outlines visit set bits of the visible pickable masks. Cursor rings
and dotted grids batch points in C. Nested clips intersect with their parent
so a child control cannot draw outside a panel. The viewer sends a synthetic
refresh on the first poll and when controls change. The default brush also
requests one after presentation to track a stationary pointer as the camera
moves. The HUD demo handles motion with four numeric arguments to avoid
allocating an event table for each drag update.

In local trials at 640 × 384 (`-O2`, seed 57017, Xvfb and Lavapipe),
alternating implementations over 260 solo ticks and dropping the first 20
frames gave these median times on the main thread. Drawing the sketchpad
grid in one call reduced the whole drawing callback from 124 to 54 µs.
Omitting the extra frame fields reduced frame construction from 11 to 6 µs
in chat and from 8 to 5 µs in the HUD. These timings exclude presentation.
The default game still needs the detailed frame and the full world pass.
Keep small hit tests and coordinate conversions in Lua. Calling a C helper
for each one took longer in the LuaJIT trials. Replaying cached palette
commands helped a stationary pointer but rebuilding them on hover changes
cost more than drawing the controls directly.

The host validates operations and placement IDs independently of the UI.
A local visibility rule can filter nearby cursor targets by player or
team. Hidden inputs omit the target from streamed views. Use a targeted
host message for positions that should only reach certain clients.
The [local callback tests](../tests/game_local.c) check input validation and
verify that local callbacks stay outside simulation. The
[window fixture](../tests/ui/init.lua) exercises custom controls and cursor
visibility across three players.

#### Current wire contract

The wire protocol uses [streamed local views](#streaming-a-local-view). ENet
connections scope slot identity and action counters. Both endpoints must agree
on the script. Interactive rooms accept an ordinary viewer even when the host
starts with a beam. Read-only scripts own their controls on the host. Viewers
send no samples and receive zero action acknowledgments. Disconnecting a viewer
leaves all scripted actions intact.

**Local checkpoints.** Page storage and solver continuation tests use
the checkpoint codec. It stores grid and wall rows, the completed frame,
players, activity, transfer ledger, rigid masks, grip anchors, airborne
particles, texture references, paint and the solver image. Check the checksum and digest,
rebuild caches and verify solver references in a separate world before
publishing. Solver images require the same build.

Each 9-byte player record contains 16-bit x and y, two 16-bit velocity
components biased by 342 and one byte of flags.
Bits 0 through 5 store spawn, ground, heat, flight, swimming and left-facing
state in that order. The rigid section stores one body handle per slot.
Verify that each present handle maps to a distinct dynamic body with locked
rotation and the player's published position and velocity.
The initial digest covers the game seed and any messages emitted while
generating the starting terrain. Replay checks this digest before the first
gameplay callback consumes those messages.

A frame starts with a little-endian 64-bit tick and a one-byte slot mask.
Bit 7 selects signed 32-bit world coordinates for the entire frame if any
sample lies outside the starting rectangle. Otherwise the frame uses the
compact 16-bit representation. Each present slot carries x and y, an operation byte,
a radius byte and a 32-bit action number followed by one byte for movement,
cursor visibility and prop layer. A host departure uses the same slot layout
with the departure tag in the operation byte and zero in all other fields. The
simulation removes the avatar, its body, and its grips before applying that
tick's inputs. A recording stores a one-byte length, the frame before any
Lua replacements and an eight-byte post-step digest. Sessions with host gameplay callbacks
then append a one-byte lobby mask with bit zero set for the host, followed by
a one-byte mask of remote senders. Each set sender bit contributes a nonempty
[message batch](#lua-messages) prefixed with a 16-bit byte count in ascending
slot order. Reject senders outside the lobby or the remote slot range. Replay
runs the same callbacks with these inputs.
The post-step digest includes requests, outgoing messages per slot and the public replica alongside private script
state. The primary grid's tile hashes follow for diagnostics. An explicit
end marker closes the recording.

The host takes the last received held sample at cutoff and retains it for
two missed ticks. On the third it clears the sample and cursor.
In the demo, leaving the room hides the cursor and releases the brush
while keeping keyboard input live.
A player repeats the oldest queued stamp until the host acknowledges it in a view.
The host accepts its number once per connection. Retries carry the latest
movement keys so steering continues during confirmation. Queue overflow
raises a catchable Lua error. The demo finishes an active paint stroke
on Escape or terminal Ctrl+C. On normal exit the player waits up to 2.5 seconds
for outstanding presses and messages from local input callbacks. A second exit
request skips the wait. The player reports any unconfirmed edits.
The client then waits up to 2.5 seconds for the host to acknowledge its
disconnect. ENet pings idle peers every second and also tracks acknowledgments
for reliable traffic. Its timeout allows at least 20 seconds for a stalled
viewer to recover. A disconnect event releases the stream, clears the
slot's interactive controls, and queues the avatar's departure. If the slot
is reused before that tick, the replacement client receives its first view
after the departure is sealed.

The [simulated Wi-Fi test](../README.md#simulate-wi-fi) routes each client's
UDP traffic through a separate loopback socket. Faults below ENet exercise
sequencing and retransmission. The disrupted link drops traffic from 2.9 to
3.15 seconds after its first datagram, spanning the second scripted cut.
Check for two confirmed cuts per player and compare the tick-240 digest on
host and replay. Reading the recorded frames verifies that each cut appeared
exactly once. Radio contention and presentation latency still need physical
tests.

### Streaming a local view

[Host or join](../README.md#share-the-room) to use streaming. The host
advances every sealed tick and optionally writes a recording. The client allocates a `StreamView` and a bounded decode buffer.
It never builds the initial room, loads a full checkpoint, runs Box2D or
compares a local view to the global digest. Screen-space culling of commands
would break the simulation. A pressure pass can follow a connected pool out
of view and back in one tick. A cut can affect a distant part of a rigid body.

**Interest and lifetime.** The initial handshake and each reliable view
acknowledgment include the requested width and camera. The host selects an
existing grid for the requested character or world center. The default follows
the client's own slot. Camera requests never change simulation activity. A bit
mask identifies spawned slots across grids so Lua can select a distant
character without streaming every pose. When the viewer and camera occupy
different grids, the viewer's pose includes its source origin. Input sampling
and Lua queries use that position. The renderer projects the character into
the camera grid and predicts movement only inside the live crop.
Each window keeps its camera setting
in C. Lua receives a notification when the viewer slot or spawned set changes,
so holding a position or following a character requires no per-frame camera
callback. The host sends the confirmed camera and each nearby actor's width.
Both endpoints derive the crop from the update so a pending resize or camera
change cannot affect delta decoding. The client presents the confirmed crop
until the next one arrives.

Add two live tiles per side for camera easing, shading and tool previews, then
one prefetched ring. Round out and clip to the grid. The default view covers
at most 15 × 11 live tiles and 17 × 13 total. A 21 × 17 ring buffer accommodates
the widest and tallest crops without relocating shared tiles. The outer ring
freezes at its last transmitted contents even if the host changes those tiles.
On entry to the live area, send the difference from that cache. On eviction,
forget the baseline. A newly covered coordinate always starts from zero,
including when its ring slot used to hold a different tile. Camera lag is
limited to 40 cells from confirmed center. A tall placement preview can
extend beyond the live tiles. The client treats missing cells as rock.
These subscriptions never affect host simulation activity.

**Transport.** The connection checks protocol version 44 and the rules fingerprint.
The hello carries an eight-byte optional stop tick, a one-byte script ID and
the two-byte initial view width, followed by the required game name. The
remaining bytes encode the name without a terminator. The host requires an
exact byte match with its Lua-configured name. It disconnects a client with a
different name or a past stop tick before sending terrain. On the reliable
ordered control channel, send a compressed local baseline, then differences
from the last queued view.

Each WINDOW or WINDOW_GAME packet starts with the tag and a one-byte lobby mask including
the host and recipient. On the first packet the view seed and a frozen asset
manifest follow the mask, before the compressed data. Multibyte values are
little-endian.

1. The eight-byte view seed drives local shading and sparks.
2. Each of the 35 texture roles in [declaration order](../src/texture.h)
   has a 16-bit image ID. Zero leaves the role unbound. Five bytes follow for
   stencil width, height, horizontal and vertical parallax divisors and
   ticks per animation frame.
3. One byte counts the bound placements. Each six-byte entry has one byte
   each for the ID (64 through 254), width, height and flags, followed by a
   16-bit mask ID. Zero mask ID means a solid rectangle. Bit 0 of the flags
   selects a bottom pivot, bit 1 selects the background, and bit 2 permits
   a foreground prop to be placed on the background layer. Reject flags
   above 5 and require strictly increasing IDs.

The client validates the manifest, game data and baseline before publishing
the view. The host sends shared catalog images on the asset channel.
WINDOW_GAME compresses [game data](#lua-messages) and the following view
update together in one Zstandard frame. The first view always uses this
form. Subsequent packets omit the seed and manifest. When there are no
events and the replica is unchanged, WINDOW compresses just the view update.
Updates carry base and target ticks, cumulative action and input sample
acknowledgments, and nearby avatars, cursors and grips. A remote stroke
can be visible while its owner is far away. Filter the two positions
independently. For each live or newly cached tile in row order
send a change mask, then XOR bytes for changed planes only. The planes are
composited material, texture reference or inline ink, pickable, airborne,
foreground and background. Compare art separately against each viewer's
queued baseline. For a changed art plane, bits 6 and 7 of the tile mask
select plain and loading fills respectively. Either fill uses just the flag
byte. With both bits clear, send a nonempty 64-bit row mask and the XOR
differences for the selected rows in ascending order. Group all selected
pixels by byte significance, low byte first. This lets Zstandard compress
repeated IDs separately from adjacent source offsets. One changed row
costs 264 bytes before compression, including the row mask.
On changed material planes, first
predict aging fire and rising smoke from the old tile and tick gap. Both endpoints use the same guess,
even for a stale tile. The XOR difference corrects every miss. Unchanged
tiles never advance on their own. Skip prediction for gaps longer than a
smoke particle's lifetime. Compress with Zstandard level 8. Compute ENet's
network-order CRC32 with zlib across the header and payload buffers.
Publish all layers together after checking the base, tick
range, lengths, inline ink and acknowledgments against the samples and actions sent.
Check ink after reconstructing each changed pixel against its old value.
Shared images may still be in transit. Every dynamic offset must resolve
against the dictionary for this update.
A broken stream terminates the connection. Rejoin for a fresh local baseline.

Normally send every second tick, sooner on a newly accepted action. After
three outstanding views, wait for an application acknowledgment and combine
further changes into the next update. The final tick or requested stop tick
can force one more send. Reliable delivery can still delay later views
behind a lost fragment. The queue limit bounds outstanding views, not delay
or bandwidth. Other peers have independent baselines and queues.

**Feedback.** The client samples at 60 Hz and uses the shared player
controller against confirmed cells and foreground masks. Players can cross
freely in the preview and on the host. Approximate the four free-motion
substeps with the incoming velocity plus five eighths of the velocity change.
Only the host resolves pushes and impacts. Rebuild the
displayed pose by replaying up to eight unacknowledged samples, applying
each jump, kick or flight toggle once. Keep one second of input history
so a brief stall holds the predicted pose at the eight-sample limit. Once
the history runs out, fall back to the confirmed pose. Tint pending edits
separately. Damage, terrain, fragments and the
next collision field always come from the host. A skipped or delayed input
can cause a visible correction.

#### Lua messages

The [Lua API](../LUA.md#client-and-host-messages) delivers ordered events and
[public topics](../LUA.md#public-state) with each confirmed view. A late join
needs the current score but should never replay prior score notifications.
An event uses an 8-bit topic length, a little-endian 16-bit payload length
and the two byte strings in order. Each topic has 1–255 nonzero bytes.
Each peer payload holds one binary value. The fixed batch buffer holds
8 KiB per destination per tick or view, including headers and topics.
A combined backlog holds up to 65,535 bytes.

The [Lua codec](../src/game_data.c) automatically encodes peer messages and
public values. Both use the same data model as the explicit
[serialization helpers](../LUA.md#data-serialization). Object keys are sorted
by byte value for replay. The [binary reader](../src/binary.c) checks wire
values, including key order, before admitting a request or publishing a
view. The recipient decodes a fresh value for the registered topic handler
or the general callback.

Each client stages requests from editable input callbacks in the outgoing
batch for slot zero. The next confirmed view takes these requests before
running gameplay callbacks, which append to the same budget. This works
even if the game has no view handler. The client appends the events to
its reliable three-byte WINDOW_ACK header. For batches of at least 256 bytes
the client tries Zstandard level 1 and sends COMPRESSED_ACK if smaller.
The width remains in the header. The host decodes exactly one frame into
at most 8 KiB before validating the batch. During normal shutdown the client
waits for three more views after sending the last input message. At most two
later views can already be in flight, so the third ordinary view requires
the host to receive the acknowledgment and advance a tick. The host's final
view and explicit tick limits can end the session sooner.

The acknowledgment path bounds submissions by the number of outstanding
views and orders them relative to joins. Validate the entire batch before
admitting it.
Derive remote sender identity from the peer. Editable host input writes directly
to the slot zero queue through the same Lua function. A single event can use
the entire 65,535 bytes available in that queue and its recording. Record both kinds
of requests and deliver them in ascending slot order, preserving the order
within a slot. Disconnect clears pending input and output. A scripted
spectator also gets a leave boundary before the host reports a reused slot.

Host Lua stages events using the sealed membership, independent of networking.
Broadcasts use one bit per recipient and check the space in every destination
before writing. The host frames the event in the first batch and copies that
record to the remaining recipients.

Each connection collects its output on every broadcast tick, even if the view
will be skipped. The host copies each locally encoded batch and its event count
into the connection backlog without parsing those values again. The final view
uses the same collection rule. Overflow retires just that connection, including
during shutdown.

Each WINDOW_GAME starts its compressed contents with a 16-bit event byte count, a 32-bit
replica byte count and a one-byte full snapshot flag, followed by ordered
events, replica records and the world view. Each record carries an 8-bit
topic length and 32-bit value length, the topic and its binary value. Zero
value length deletes a topic in a delta. Network and replay readers validate
all framing and values before delivery. The Lua dispatcher looks up the
registered handler table once per batch.

Lua accesses [public topics](../LUA.md#public-state) through one `net.topic`
userdata per game. Its C metamethods validate each read and assignment. A Lua
table with raw fields could bypass those checks on later assignments. The host
encodes each assigned value immediately, using 256 bytes of stack space for
small results and Lua-owned storage for larger ones. The first actual change
in a tick stages the index. Reassigning an identical value or deleting an
absent topic skips that copy. Only a successful tick publishes the staged index.

The [replica store](../src/replica.c) groups the sorted index into pages of
up to 64 immutable records. A small store holds its only page pointer inline.
The committed state, tentative host writes and last queued view for each peer
share unchanged pages. Staging a tick copies one directory pointer per page.
The first write to a shared page copies only that page's record references.
An insertion splits a full page.

The host skips matching page pointers when comparing a peer's baseline
with the current state. Inside changed pages it compares record pointers.
Distinct entries with the same name still need a byte comparison because a
topic can change back between views. Even when the delta is empty, the host
refreshes the baseline to avoid repeating that comparison. The client keeps
its existing records for those topics. On receipt it reuses unchanged
pages that are at least half full and repacks smaller runs as it merges the
sorted records. Page boundaries are local to each snapshot and have no effect
on wire bytes or replay digests. The first view sends all topics.
If deletions make a delta larger than a full snapshot, send the snapshot.
Checkpoints and views encode the public store length in four bytes. The host
grows its scratch buffer to fit the snapshot alongside the world and messages.
The client grows its buffer using the uncompressed length in the Zstandard
frame after checking it against the field widths. Each compressed view must
still fit a single reliable packet. The fragment payload at the negotiated MTU
and ENet's reliable sequence window determine the packet capacity. A local
checkpoint allocates enough space for the full snapshot and the rest of the
session. Checkpoints and replay digests use topic order independent of
insertion order.

The client stages the update against its previous view and installs it
before callbacks, including startup. Input and drawing callbacks can read
the installed state directly. A [local reader](../LUA.md#public-state) holds
one immutable entry and its decoded Lua value. An identity check skips decoding
on unchanged frames. Holding a reference prevents address reuse after updates.
Ordinary reads still decode independent copies. The [loopback test](../tests/net/recovery.c)
checks two clients, large values, private replies, skipped views, reuse and
a final odd tick.

#### Binary Lua values

One tag holds an integer from −32 to 127, a string length up to 28 bytes,
an array or object count up to 12, a boolean or a null. Integers from
−2,048 to 2,047 that need a second byte put the sign and three high bits
in the tag. For a negative integer `n`, the unsigned argument is
`-1 - n`, so −1 stores zero. Wider integer arguments use 16 or 32 bits.
All remaining finite numbers, including negative zero, use a 64-bit double.
Longer lengths use 8, 16 or 32 bits. Multibyte fields use little-endian
order. Both readers reject redundant encodings and unsorted or duplicate
keys. This gives each supported value a single byte representation for
replica comparisons.

The encoder uses Lua's table length as a candidate array count. On each
step of `lua_next` it reads the next required index with `lua_rawgeti`.
This saves two Lua calls to check the iterator key's type and number in
exchange for one indexed lookup. A missing index is an error. Once every
index from 1 through the candidate length is present, any extra key
would make the entry count too high. This also works for indices stored
in the hash part of the table. Each Lua state tracks explicit arrays in
a weak set under a private registry key so empty arrays keep their shape.

For objects the encoder keeps key-value pairs on the Lua stack and sorts
an index by key bytes. This avoids another table walk and a hash lookup
per value. Keys up to eight bytes fit in the pointer slot of the index.
Comparing their zero-padded bytes most significant byte first, then their
lengths, preserves byte order even for keys containing NULs. Longer keys
use a byte comparison. Up to 16 fields use a local index and insertion
sort. Larger objects can keep up to 1,024 pairs on the stack and use a
Lua-owned index. A merge sort compares keys directly and uses the same
allocation for temporary space equal to half the index. Only the left
half needs a copy because the merge never overtakes the unread right
half. To bound stack growth across nested objects the encoder
stops reserving extra slots when an object starts with 1,024 or more
slots in use. Objects that outgrow their reservation use a Lua-owned
copy of the longer keys and look up each value after sorting.

Peer sends and topic assignments share the same 256-byte scratch buffer
design. Before writing a table the encoder reserves at least one byte
per value plus the header and, for objects, the key bytes and at least
one byte per key length. An array of 4,093 one-byte numbers therefore
spills directly into a single 4,096-byte allocation. Numbers go straight
into the buffer when there is room for the widest encoding. A send
copies the encoded bytes directly into the outgoing batch without
interning a temporary Lua string. The JSON and binary codecs walk nested
tables iteratively. Small traversal stacks stay local and grow into Lua-owned
storage as needed. The wire validator saves a parent only when more entries
follow the child, including the previous key for an object. Short lengths
come directly from the tag. Separate
16-bit and 32-bit integer paths let the compiler specialize the shared
little-endian reads and writes.

`make bench-codec` measures [one value at a time](../experiments/codec.c).
The message path encodes, frames, validates, reads and decodes one event.
The replica path encodes a value, creates a one-topic store, writes and
reads a full snapshot, decodes the topic and releases both stores. The
table records the initial format comparison, before the single-pass array
encoder. It shows medians of seven runs pinned to one logical CPU on an
i7-12800H with GCC 16.2 at `-O2` and LuaJIT 2.1. Bytes exclude framing.
Times exclude callbacks, compression and transport.

| Value | CBOR bytes | Binary bytes | CBOR message (ns) | Binary message (ns) | CBOR replica (ns) | Binary replica (ns) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Score of 100 | 2 | 1 | 98 | 73 | 113 | 110 |
| Six-byte ping | 7 | 7 | 104 | 87 | 119 | 124 |
| Ready flag in an object | 8 | 8 | 356 | 261 | 382 | 303 |
| Four damage fields | 28 | 24 | 836 | 565 | 859 | 604 |
| 128 integer coordinates | 306 | 235 | 7,337 | 6,700 | 7,354 | 6,726 |
| 128 fractional coordinates | 1,154 | 1,154 | 8,273 | 7,142 | 8,387 | 7,243 |
| 24 chat lines | 578 | 578 | 11,339 | 8,756 | 11,371 | 8,755 |

A prototype with 32-bit lengths and doubles for all numbers used 74 bytes
and 872 ns for the damage message. Giving CBOR the same small-object and
send-buffer optimizations brought that message to 653 ns and its replica
to 695 ns. The compact format still reduced both costs and saved four
bytes. The benefit depends on the data. The six-byte ping took 5 ns longer
to replicate, and validating the chat batch alone took 587 ns against
493 ns for CBOR. Containers with 13 to 23 items also need one extra byte.

In nine alternating runs of [`make bench-topics`](../experiments/topics.c)
on the same machine, median CPU time to read `net.topic.hp.A` from a
committed two-number table fell from 160 to 136 ns. Assigning the table
after changing one number fell from 346 to 248 ns. With 4,096 additional
topics, one callback and commit took 361 ns for an unchanged score
(315 ns with CBOR) and 7.99 µs for a changed score with either codec.
Writing a delta for one changed topic took about 1.8 µs per view, or
3.4 µs including the baseline update, with either codec. That step
copies values already encoded by the host.

We compared the optimized codec with the initial binary implementation
(`e09b14a`) using the same machine, compiler and flags. The table shows
median CPU times across nine runs of each benchmark binary on logical
CPU 6, alternating which build ran first. Encoded sizes stayed the same
across all seven workloads. For 128 integer coordinates the median encoding
time fell from 4,693 to 3,027 ns, validation from 510 to 192 ns and decoding
from 1,120 to 935 ns.

| Value | Message before (ns) | Message after (ns) | Replica before (ns) | Replica after (ns) |
| --- | ---: | ---: | ---: | ---: |
| Score of 100 | 73 | 64 | 112 | 99 |
| Six-byte ping | 86 | 79 | 124 | 119 |
| Ready flag in an object | 260 | 235 | 294 | 283 |
| Four damage fields | 568 | 468 | 598 | 519 |
| 128 integer coordinates | 6,519 | 4,375 | 6,586 | 4,396 |
| 128 fractional coordinates | 7,028 | 5,151 | 7,100 | 5,245 |
| 24 chat lines | 8,612 | 7,393 | 8,630 | 7,464 |

We added workloads for larger objects and wide integers and ran both
`d45ec34` and `ce67ef1` with the expanded benchmark.
The table shows median CPU time over nine runs per build, alternating
which ran first, on logical CPU 2 of the same machine with the same
compiler and flags. Payload sizes were unchanged for all ten values.

| Value | Bytes | Message before (ns) | Message after (ns) | Replica before (ns) | Replica after (ns) |
| --- | ---: | ---: | ---: | ---: | ---: |
| Score of 100 | 1 | 70 | 65 | 110 | 103 |
| Six-byte ping | 7 | 86 | 77 | 133 | 121 |
| Ready flag in an object | 8 | 258 | 244 | 306 | 281 |
| Four damage fields | 24 | 517 | 461 | 561 | 502 |
| 128 integer coordinates | 235 | 4,844 | 4,709 | 4,986 | 4,704 |
| 128 wider integers | 411 | 5,752 | 4,860 | 5,795 | 4,823 |
| 128 fractional coordinates | 1,154 | 5,618 | 5,541 | 5,671 | 5,517 |
| 16 fields | 105 | 2,455 | 1,435 | 2,480 | 1,467 |
| 256 scores | 2,328 | 40,449 | 28,491 | 40,577 | 28,381 |
| 24 chat lines | 578 | 8,403 | 7,622 | 8,421 | 7,673 |

Encoding 16 fields fell from 1,678 to 792 ns. Validating the wider
integers fell from 438 to 242 ns. Fractional coordinates showed the
smallest overall gain and took longer to decode alone (1,182 ns against
1,119 ns). In nine paired runs of `make bench-topics` with 4,096 extra
topics, writing a delta for one changed score fell from 1.94 to 1.24 µs
per view, or from 3.53 to 2.88 µs including the baseline update. An
unchanged tick took 366 ns against 358 ns.

We measured indexed array reads, merge sorting and buffer reservation
against `ce67ef1`. Both builds ran the same expanded `make bench-codec`
workload on logical CPU 2 of the i7-12800H with GCC 16.2 at `-O2` and
LuaJIT 2.1. These are median CPU times over nine runs per build,
alternating which ran first. Payload sizes matched for all 12 values.

| Value | Bytes | Encode before (ns) | Encode after (ns) | Message before (ns) | Message after (ns) |
| --- | ---: | ---: | ---: | ---: | ---: |
| Score of 100 | 1 | 17.6 | 15.5 | 61.2 | 60.5 |
| Six-byte ping | 7 | 20.0 | 15.0 | 73.6 | 66.8 |
| Ready flag in an object | 8 | 98.5 | 93.9 | 225.6 | 222.8 |
| Four damage fields | 24 | 204.1 | 188.7 | 433.9 | 424.6 |
| 128 integer coordinates | 235 | 3,030 | 2,551 | 4,280 | 3,654 |
| 128 wider integers | 411 | 3,120 | 2,584 | 4,446 | 3,843 |
| 128 fractional coordinates | 1,154 | 3,428 | 2,877 | 4,994 | 4,378 |
| 4,093 one-byte numbers | 4,096 | 95,571 | 77,146 | 115,017 | 95,486 |
| 16 fields | 105 | 757 | 674 | 1,366 | 1,315 |
| 256 scores | 2,328 | 18,327 | 13,151 | 26,984 | 21,569 |
| 513 roster entries | 3,359 | 56,726 | 26,583 | 75,641 | 45,899 |
| 24 chat lines | 578 | 3,949 | 3,712 | 7,225 | 6,906 |

The 513-entry object benefits most because its pairs now fit on the
Lua stack. Replicating it took 45.4 µs against 75.8 µs. Validation and
decoding changed little in isolation. The largest measured increase was
2.9% for decoding 256 scores. In the paired `make bench-topics` runs a
table assignment fell from 193 to 186 ns and a changed tick took about
7.9 µs with either build.

**Shared topic pages and message collection.** We repeated both benchmarks
against `f931a63` with GCC 16.2 at `-O2` and LuaJIT 2.1 on logical CPU 2 of
the i7-12800H. These are medians of nine runs per build, alternating which
ran first. The topic benchmark changes one score among 4,098 topics. It
builds the client baseline by decoding a full snapshot before timing the
delta merge and release of the resulting snapshot.
Collection copies one previously encoded event to one peer's backlog using
each build's host path. It is timed separately from the codec round trip.

| Workload | Before (µs) | After (µs) |
| --- | ---: | ---: |
| Host tick with identical assignment | 0.341 | 0.282 |
| Host tick with changed score | 7.866 | 0.501 |
| Write delta and refresh peer baseline | 2.589 | 0.187 |
| Stage and release client update | 20.589 | 0.515 |
| Collect 24 chat lines | 0.252 | 0.007 |
| Collect 513 roster entries | 2.664 | 0.033 |
| Encode 513 roster entries | 25.689 | 22.521 |
| Roster message through decode | 45.086 | 41.207 |

All 12 codec workloads kept the same payload sizes. The full round trip for
a one-topic score snapshot took 107 ns against 99 ns. Message times for
numeric arrays increased by 2% to 6%, with the largest increase for 4,093
one-byte numbers. These CPU measurements exclude compression and sockets.

#### Texture delivery

A joining client creates an empty [catalog](../src/texture.c). Only image
packets from its current host populate it. Host, solo and replay modes
initialize their local catalogs through the game script. Local viewers use
the same manifest as remote viewers. The renderer indexes texture roles
directly. Each local game script supplies its own labels, controls and
layout. The host rejects unbound placement IDs and unauthorized layer
changes. Simulation behavior and Lua handles stay on the host.

**Private images.** IDs `0xf000` through `0xf07f` index a dictionary owned
by the snapshot. Each viewer gets only the entries referenced in its live
tiles. Movement usually changes just the source offsets. Replacement and
retirement travel in the same reliable WINDOW update as the tile deltas.
This prevents a delayed image packet from changing a reused slot.

Bit 7 of the actor mask signals a dictionary update after the tile data.
Each record holds a one-byte slot, a 32-bit version, a 16-bit length and
that many palette bytes. The final four bytes give the total length of
the records. Slots increase strictly. Each update advances the slot's
version by one modulo 2³², starting at one. A zero length retires it.
The receiver checks the preceding view tick, versions, pixels and offsets
before changing the baseline. Shorter replacements also require checking
unchanged rows of live tiles that may reference the slot.

When a tile goes to sleep, both endpoints convert its private references
to inline ink using the previous dictionary. Newly prefetched tiles and
tiles copied across grids also carry inline private art. Waking a tile
therefore uses the same XOR baseline even after repeated slot reuse. No
dictionary, slot version or peer state enters a checkpoint.

**Shared images.** IDs outside this range keep their meaning for the session.

The host schedules images directly from each viewer's most recently
queued tile cache. This covers both joining and subsequent views. The
host can send a newly referenced image before the viewer acknowledges
the view. Interactive sessions also preload the spray stencil. A viewer
that selects Spray before the stencil arrives waits for the preload.

Only the sender counts cached pixels per image ID. Keep separate counts for
live tiles and the sleeping ring. A shared image takes the higher priority
and travels once. When the camera moves, transfer counts for tiles crossing
the boundary, even when the tile bytes stay identical. Use the queued
pixels before applying new deltas. A mask per tile identifies rows with
references, so the transfer can skip inline art and count runs of equal
IDs together. Update counts as art rows change, including transitions to
uniform tiles. Clear counts when the grid origin changes. Removing the
last reference cancels unsent automatic delivery. A queued image stays in
flight. Image arrival leaves the view and its XOR baseline intact.

A spawn handler can pass a shared image ID to `net_push_texture(net, 0, id)`
to preload it for all connected viewers. A nonzero slot targets one
viewer. Clients can pull images outside the cache through
`net_request_texture` or by sampling missing backdrop and preview images.
Explicit pushes and pulls persist across view changes, even before
registration. Overlapping demand coalesces per connection. Idle queues
wake on demand changes, acknowledgments and catalog changes. Reconnecting
starts with an empty catalog and fresh demand.

Assets have their own reliable ordered ENet channel. Each client pump
sends at most one request. A request lists 1–64
strictly increasing nonzero 16-bit IDs after its tag. The host intersects
the viewer's demand with the catalog's live IDs, skipping requests that
await registration. Among images that fit, serve pulls for the manifest's
bound images and preview masks first, including the implicit request for
the interactive spray stencil. Then
serve live tiles, other reliable pulls, the sleeping ring and finally
speculative pushes. Break ties by ascending ID.

Each data message contains one Zstandard frame after the tag. It holds
1–64 images of the same priority in strictly increasing ID order. Each
record contains a 16-bit ID, 16-bit width and height, a one-byte name
length, name bytes and one palette byte per pixel. Dimensions and name
length determine where the next record starts. Bound decompression to
`TEXTURE_BYTES`. Accept identical retransmissions. If any record fails,
undo new registrations in reverse order, preserving the original catalog,
its revision and existing borrows. Acknowledge a complete batch with its
first ID. Each acknowledgment must match the oldest outstanding message.

Each viewer has a window of up to four unacknowledged asset messages
totaling at most 72 KiB of application data including tags. Limit each
pump to four compression attempts per viewer. One maximum-size image
always fits in an empty window. Remember the wire size of a deferred
image and use the remaining space for smaller requests. Speculative
pushes wait while a requested image is deferred.

Group small records up to 24 KiB before compression. Add records only
while Zstandard's size bound fits the remaining window. Larger images
travel individually. This keeps a speculative compression failure
attributable to one image. Plan batches from dimensions and stored name
lengths. When several viewers need the same ordered list during one pump,
copy and compress the pixels once in the host's existing scratch buffers.
ENet copies each outgoing message. View updates and inputs progress
independently.

Retirement cancels unsent demand. Intersect the retired word index with
each viewer's pushes, pulls and sent images to skip unrelated retirement
history. For images sent to a viewer, including those still in flight,
queue a `TEXTURE_RETIRE` tag and a strictly increasing
list of 16-bit IDs on the same ordered asset channel. Each batch precedes
any new images that may need the freed names or slots. The receiver validates
the complete list against its live images before freeing them and
acknowledges the batch with ID zero. Retired references in an older view
fall back to bare material without changing the delta baseline.

Draw through the viewer's catalog every frame. Missing images, transparent
pixels and out-of-range offsets use the bare material. On a background
prop, a zero reference means burning wood. A nonzero reference that
resolves to zero still draws an unpainted surface under any liquid.
A late image can therefore improve the same confirmed frame without
changing the tile cache, its XOR baseline, hit masks or the simulation.

Requesting a masked placement preview fetches its image. Show
neutral bounds and skip collision hatching until the image arrives. Sample
the downloaded dimensions for both the outline and the occupied cells.
The spray preview also waits for the downloaded stencil. A player can
still place the prop while its preview is pending.

The viewer also requests the player robe, recolors it for each slot and
animates it locally. A solid marker keeps the player visible during transfer.

The [demo generator](../demos/default/assets/procedural.lua) computes the ridges
and forest in panorama coordinates to keep branches and slopes continuous
across tile edges. It interpolates the last ridge segment back to the first
peak. It then registers one tile at a time. The backdrop occupies 18 images
of 240 × 240 pixels each. The viewer requests only the tiles it samples. A sky gradient
shows through missing and transparent pixels. The upper row of stars
repeats during high flight. Each draw refreshes the tile pointers, maps
screen columns to the wrapped panorama and calculates the gradient and
underground fade once per screen row. Only samples that need a missing
tile request it. Headless clients skip backdrop requests.

Encoding the 25 world images (excluding the robe) with `texture_encode` and Zstandard
1.5.7 at level 1 took 22,530 bytes, including 20,975 bytes for the
backdrop. The uncompressed messages totaled 1,042,112 bytes. These
counts include message tags and exclude ENet headers and acknowledgments.
Each viewer pays only for the images delivered to it.

An earlier trial measured the interval from the first view to the last
of 13 images in `--beam`. Each row shows two paired runs with a headless
host and a Vulkan viewer under Xvfb and Lavapipe. Both configurations sent
11,918 image bytes. Camera movement triggered the last sky tile requests
about a third of a second into the run, so the window had little effect on
loopback without added delay.

| Added round-trip delay | One outstanding image | Four-image window |
| --- | ---: | ---: |
| None | 348, 346 ms | 349, 348 ms |
| 20 ms | 415, 415 ms | 369, 368 ms |
| 80 ms | 991, 1,007 ms | 427, 426 ms |

**Moving art.** The `make bench-assets` motion trial translates a detailed
32 × 32 image one cell per view for 120 views. It encodes and validates the
views, checks each displayed pixel and compresses with Zstandard level 8.
The compressed views totaled 121,104 bytes with inline ink and 14,922
bytes with a reusable skin, including the initial transfer. This isolates
translation. Rotation and frequent replacement change the compression ratio.

**Scene transfers.** Run `make bench-assets` for 2,000 generated images
per scene, one host and four loopback viewers. The timer covers queuing,
compression, ENet, decoding, registration on viewers and all acknowledgments.
It excludes startup, generation, pixel comparisons and retirement. Bytes
count application payloads across all four connections, including tags.
The baseline used individual images and requests at `09faf5f`. Times are
medians of five alternating runs pinned to CPU 6 of an i7-12800H with GCC
16.2.0, `-O2 -g`, ENet 1.3.18 and Zstandard 1.5.7.

| Workload | Individual CPU ms | Batched CPU ms | Host bytes, individual → batched | Viewer bytes, individual → batched |
| --- | ---: | ---: | ---: | ---: |
| Push 1 × 1 | 43.757 | 1.530 | 219,560 → 40,208 | 24,000 → 384 |
| Push 32 × 32 | 124.198 | 44.052 | 5,816,952 → 5,319,068 | 24,000 → 1,608 |
| Pull 32 × 32 | 123.227 | 47.355 | 5,820,472 → 5,350,724 | 48,000 → 19,500 |

With one viewer behind the UDP relay at 20 ms round trip and no jitter or
loss, the 1 × 1 push took 163 ms and the 32 × 32 pull took 707 ms through
the final acknowledgment. The individual messages took 10,160 and 10,176
ms respectively. These are median elapsed times from three alternating
runs. The endpoints pumped continuously on loopback.

**Checksum and request batching.** The following medians compare five alternating
runs of `make bench-assets` on the same CPU and build flags against
`0ed9d2d`. The workloads include one host and four viewers. Profiling
identified ENet's byte-at-a-time checksum and per-pixel palette validation
as major costs. The measured build used zlib 1.3.2 for the same CRC32, an
inline palette lookup, indexed bit sets and up to 64 IDs per pull.

| Workload | Baseline CPU ms | Optimized CPU ms | Host bytes | Viewer bytes |
| --- | ---: | ---: | ---: | ---: |
| Push 1 × 1 | 1.475 | 1.181 | 40,208 | 384 |
| Push 32 × 32 | 44.022 | 23.426 | 5,319,068 | 1,608 |
| Pull 32 × 32 | 47.249 | 22.175 | 5,318,852 | 17,736 |

In a separate trial a host changed a barrel's 10 × 12 image eleven times.
Each image used a fresh ID. One viewer connected via the UDP relay with
no jitter or loss, and both endpoints pumped continuously. At 20 ms
round-trip delay, median time from broadcast to receiving both view and
image was 10 ms. At 80 ms it was 40 ms. Waiting for a pull after each
view took 30 and 120 ms respectively. The viewer sent four application
bytes per change for the two acknowledgments. The measurements exclude
presentation and assume space in the asset window.

**Transfer measurements.** Seven alternating runs of the `make bench-assets`
workload compared the current implementation with `8aef9ed` on CPU 6 using
the same toolchain and flags as above. Both builds ran the same four scenes.
The masked scene uses the low bit of each pixel's noise value to make
roughly half the pixels transparent. Times are median CPU milliseconds
for one host and four loopback viewers to transfer 2,000 images.

| Workload | Baseline CPU ms | Current CPU ms | Host bytes | Viewer bytes |
| --- | ---: | ---: | ---: | ---: |
| Push 1 × 1 | 1.187 | 1.131 | 40,208 | 384 |
| Push 32 × 32 | 23.505 | 20.619 | 5,308,868 | 1,044 |
| Pull 32 × 32 | 22.381 | 19.472 | 5,313,396 | 17,256 |
| Masked push 32 × 32 | 49.258 | 21.855 | 4,028,212 | 1,044 |

In three alternating runs through the UDP relay with one viewer at 20 ms
round trip, the median 32 × 32 pull took 461 ms through the final
acknowledgment, down from 705 ms. Trial caps of 32, 48 and 64 KiB gave
similar times to 24 KiB, so the sender keeps the smaller fragment groups.
Adding up to 5 ms of jitter per direction and 0.5% simulated packet loss
gave 1,057 ms at `8aef9ed` and 738 ms here. These trials pumped continuously.

A second trial ran the same pull alongside 90 simulation ticks with
12 rock stamps spaced 100 ms apart. All 45 views arrived in each run.
Across three runs per build, median time from sending a stamp to receiving
its confirmation stayed at 27 ms on the delay-only link. With jitter
and loss the medians were 31 and 29 ms respectively.

To isolate retirement history, four connected viewers stayed in the
initial room while the host registered and retired 60,000 unused images.
The next 4,000 register, retire and pump cycles took 1.816 ms of CPU
time versus 55.584 ms at `8aef9ed`, with no additional application bytes.
These are medians of five alternating runs.

#### Measured application downlink

Run `make bench-stream`. One 360-tick simulation has two players breaking the beam and one hovering over the dunes.
Measure compressed view messages per remote player. The interval sweep also
sends early on a newly accepted action and forces the last tick. The table
excludes initial views, texture transfers, ENet headers, acknowledgments,
retransmissions and uplink. Measurements used GCC 16.2.0, `-O2 -g`, Zstandard 1.5.7 and an
i7-12800H. Rates are decimal kbit/s.

| View update rate | Beam peer | Dunes peer |
|---|---:|---:|
| 60 Hz | 472.5 | 27.6 |
| 30 Hz (playable) | 292.1 | 16.7 |
| 15 Hz | 190.8 | 11.2 |

The initial views were 3,385 and 109 bytes. The largest live 30 Hz beam
update was 2,769 bytes. Grouping bytes within each row separately cost
4,119 bytes for the initial beam view and 295.3 kbit/s live. Grouping
across rows gave the rates in the table. The client cache and decode
buffer each use about 7.93 MiB. These figures exclude ENet, the catalog,
compression and rendering. The host holds a cache per peer plus 512 KiB
of reference counts, two indexed sets of image IDs and one 64-bit row
mask per tile. The full sender uses 8,864,856 bytes per peer. The
catalog's direct index uses 512 KiB on this 64-bit build. Pixels cost one
byte each for live images
only, up to 256 MiB if all 4,096 images have 65,536 pixels. The host
caches wire sizes by ID in 256 KiB shared across
viewers. The host `Session` reserves about 97 MiB of address
space before separate allocations for solvers and additional grids.
Resident memory depends on the number of art pages touched. In 840-tick
split runs with four remote viewers, the headless host peaked at 97 MiB
with sparse art and cropped station views, down from 203 MiB with dense
grids. Both builds ended with digest `5f321bf806166eb9`.

#### Texture CPU measurements

In the earlier solver-local cache experiment, five simultaneous flashes
took 0.479 ms per tick on average over the 30 visible ticks, including first use of each
cel. Recomputing every pixel for each blast took 2.877 ms. The p95 fell
from 3.566 to 0.892 ms. Both runs produced the same visible texel hash
(`46b95f11148d7d67`). These are medians of five alternating runs on the
same CPU and build flags as the scene transfers.

For 2,000 generated 32 × 32 images named `scene-0` through `scene-1999`,
registration took 1.69 ms and looking up all names in permuted order took
0.035 ms. With the linear name search from `4df735d` and its capacity raised to
4,096, the same operations took 6.28 ms and 4.86 ms. Each run averaged 12
catalogs, excluding catalog creation, destruction and name generation.
Retiring a scene of 2,000 images in permuted order took 0.051 ms per scene,
averaged over 29 transitions. These are median CPU times from five
alternating runs on CPU 6 with GCC 16.2 and `-O2`.

The following times are medians of three alternating runs on CPU 6 of the
same machine. The baseline used streamed images, dense art grids, full
tile deltas and per-pixel prop scaling. Encoder trials wrote the same
30 Hz view to four independent baselines with Zstandard level 8. The beam,
plain and sparse trials took 180 samples each. Sparse edits changed one
pixel in each of 60 tiles per sample. A separate 80-sample trial changed
every pixel in those 60 tiles by shifting source offsets. The split trial
drew four 10 × 6 tile station crops per tick. The prop and brush rows use
`make bench-textures`.

| Work per sample | Baseline p50, ms | Optimized p50, ms |
| --- | ---: | ---: |
| Encode four beam views | 1.822 | 1.112 |
| Encode four unchanged plain views | 0.466 | 0.126 |
| Encode four views with sparse edits | 4.317 | 0.779 |
| Decode one view with sparse edits | 0.525 | 0.013 |
| Encode four views with fully changed tiles | 5.330 | 4.197 |
| Decode one view with fully changed tiles | 0.521 | 0.393 |
| Draw four station crops | 2.134 | 0.111 |
| Publish a tick with 320 barrels | 1.715 | 1.608 |
| Publish a tick with five diagonal strokes | 0.278 | 0.210 |

The row mask adds eight bytes when every row changes. Explicitly loading
and storing the four byte planes kept that case faster than the baseline.
Tracking the last modification tick of wall art changed four-view beam
encoding by about 1% in a separate trial, within run-to-run variation.
The encoder compares mixed pages directly.

In an earlier rendering trial, the viewer read just the material for
neighbor shading, resolved each visible surface once and looked up sky
tiles once per draw. Three alternating runs on CPU 6 sampled 75 frames
each at 640 × 384 with the camera moving across the beam scene. Median
CPU shading time fell from 4.02 to 3.64 ms for a decoded view, from 3.87
to 3.58 ms with an empty catalog and from 4.56 to 3.36 ms for a local
snapshot. These times exclude SDL upload and presentation. Pixel and
requested-ID digests matched for each pair.

The current renderer packs the four mask flags into each sampled pixel
and prepares the sky coordinates once per draw. On CPU 6 with the same
flags as the scene transfers, a 640 × 384 shading trial used the beam
snapshot at tick 35 for 70 frames per run. Across five alternating runs
against `0ed9d2d`, median CPU time per frame fell from 3.356 to 2.279 ms
for the decoded view, from 3.309 to 2.345 ms with an empty catalog and
from 3.164 to 1.904 ms for the local snapshot. This includes camera and
sky preparation and excludes SDL upload and presentation. All pixel and
requested-ID digests matched.

**Earlier local checks.** With a headless demo host and four streaming demo clients
on loopback, one client paused for two seconds. All four reached tick 450
with three confirmed actions each. The full host recording replayed to the
same digest. The host queued 1,901,755 application bytes over 7.5 seconds,
about 2.03 Mbit/s including joins. This exceeds the initial 2 Mbit/s target
on average even before transport overhead. Staggered joins and the pause
make this a stress observation, separate from the controlled trace above.

In a separate headless check, the relay added 20 ms base round trip, up to
5 ms jitter each way and no loss. A client toggled flight every eight ticks
against a demo host. Over 40 actions the median time from sampling through
send and local pose prediction was 35 microseconds. Median confirmation
time was 38.1 ms and p95 was 40.6 ms. This excludes the input sampling
wait, drawing and display latency. Measure visible corrections and actual
Wi-Fi traffic on the intended machines.

Input messages carry signed 32-bit cell positions. Each streamed
view includes its signed, tile-aligned origin. The actor and tile payloads
use local coordinates. Both endpoints discard the old delta baseline when
the origin changes. Camera easing, parallax and queued actions stay in world
space across this change. See [on-demand loading](#6-five-cameras-in-one-world).

## 4. Engine boundaries

Keep one reusable simulation library. A replay file, a test harness and the live session all supply the same input to it. The listen server runs the simulation once and retains verified output for its own delayed view. It does not need a second local copy.

```mermaid
flowchart TD
    A["Player inputs and one-shot actions"] --> H["Host selects frame t"]
    H --> S["Host CPU step"]
    S --> F["Optional recording with frame and digest"]
    F --> R["Local replay verifies every tick"]
    S --> P["Host display"]
    S --> W["Per-slot view delta"]
    W --> V["Client validates and updates cache"]
    V --> D["Display with local input preview"]
```

| Component | Owns | Boundary to enforce |
|---|---|---|
| `pf_sim` in C17 | World pages, tiles, cells, deterministic queues, players, body masks and particles | Only a fixed tick and an ordered frame change the world. No sockets, real time, GPU or script callbacks in the cell loop. |
| `pf_rigid` | Box2D adapter, collider cache, shape generation, stable body IDs | Build and mutate solver objects in stable order. Keep the solver behind a small interface so recorded body effects can replace it. |
| `pf_session` | Authority, tick clock, input policy, checksums and capture | The same frame bytes feed simulation and replay. |
| `pf_net` | Datagram transport, pacing, view baselines and acknowledgments | Explicit byte encoding and bounded queues. The network thread never mutates a tile. |
| `pf_view` | Local camera, textures, sound, Lua drawing, optional presentation prediction | Reads immutable snapshots. Cosmetic randomness never affects simulation. |
| Later, `pf_game` | Gameplay objects in [Flecs](https://github.com/SanderMertens/flecs), scripted decisions in LuaJIT | Give actors stable game IDs. Collect and sort system outputs. Only the host runs state-changing scripts. |

A small interface is enough to get two processes going. An implementation may use arenas internally.

```c
/* Sketch. All types are engine-owned. Wire encoding is separate. */
bool pf_seal(PfAuthority *, uint64_t tick, PfFrame *out);
bool pf_step(PfWorld *, const PfFrame *, PfEvents *out);
PfDigest pf_digest(const PfWorld *);
bool pf_checkpoint(const PfWorld *, PfWriter *);
bool pf_restore(PfReader *, PfWorld *staging);
void pf_extract_view(const PfWorld *, PfRect view, PfView *out);
```

**Rendering.** First display a palette-indexed CPU texture in the simplest window available. For Vulkan, upload dirty rectangles through a ring of staging buffers, transition the sampled image correctly, and fence reuse of buffers still in flight. Keep a full-refresh path on camera jumps and recovery. For a 640 × 384 one-byte image, a full 60 Hz refresh is just 14.75 MB/s of local upload before padding. Profile this before building a tile atlas. See [Khronos synchronization examples](https://docs.vulkan.org/guide/latest/synchronization_examples.html).

**Compute.** Start on the CPU to keep collision data, command execution, hashing and debugging in one place. A GPU [block cellular automaton](https://github.com/GelamiSalami/GPU-Falling-Sand-CA) can be an interesting later experiment. A different update order changes results. Compare identical rules or explicitly version the new rules, and include transfers, body interaction, checkpointing and verification in any speed comparison. Lighting and purely visual embers are lower-risk compute work.

**Game startup.** [game_load](../src/game.c) runs the local game's
[init.lua](../demos/default/init.lua) in a fresh LuaJIT state. It temporarily enters the
game directory so Lua modules and ordinary file reads share one resource root.
The [Lua namespaces](../LUA.md#namespaces) each expose a private field table
through `__index`. Keeping each public table empty sends every assignment through
`__newindex`, including repeated changes to `window.title`. The namespace and
field name together identify each setting and callback. When the viewer opens,
it adds live properties to the existing `window` namespace so startup code can
keep a reference to it.
The [helpers](../src/game_helpers.c) take explicit seeds and process images as
Lua byte strings. Catalog operations retain the game through a Lua closure
and remain available in later handlers, including during finalization.
Networked launches open the transport first so the actual loopback bind
determines the automatic role. After `init.lua` returns,
[`game.on_role`](../LUA.md#role-callback) can finish local setup in the same
state. Pixelfall fixes the game name and seed setting at this point and restores
the launch directory before opening recordings or replays.

Once the host knows the seed, it invokes
[`game.on_world`](../LUA.md#world-callback) before generating the starting area or opening a window. This also covers a replay's recorded seed. The argument
is a decimal string so scripts can derive child seeds without losing bits.
Joining clients skip this callback and receive generated pixels on demand.

The main thread connects title changes to the local SDL window before calling
[`window.on_open`](../LUA.md#window-callback). The game module also runs
headlessly without SDL. Window titles stay outside the digest.

The game Lua state opens the linked
[luautf8 library](../LUA.md#utf-8-library) as `utf8`. This keeps native module
search disabled and gives headless scripts the same Unicode tables as the
viewer. Chat limits messages by byte count and truncates pasted text at
grapheme boundaries.

[Window input](../LUA.md#window-input) belongs to the main thread. SDL sends
committed text and temporary IME composition separately. Lua owns field focus,
selection and editing history. The viewer maps the logical input rectangle to
window coordinates for the native input method. [Pango layouts](../src/game_text.c)
use UTF-8 byte offsets for Lua string slicing and supply grapheme boundaries,
hit tests and selection geometry. Lua owns the temporary array sized to each
layout's style spans. Each layout retains its last caret, selection and
composition underline. The viewer draws the ranges in batches without creating
Lua tables. Each viewer indexes [Cairo text masks](../src/view_text.c) by
layout and visible ink rectangle. The renderer clips ink to the logical
viewport and active clip rectangle before allocating a color-modulated SDL
texture. After presentation it drops textures unused in that frame. This
keeps every visible label reusable and releases stale layouts as the view
changes. Window shutdown releases the remaining textures. Font metrics,
the clipboard and composition stay local. Chat submits the committed
string, including formatting markers, through the recorded request
path. The [chat formatter](../demos/chat/format.lua) converts paired markers to
style ranges for each viewer. Pango shapes the whole message in one layout so
wrapping and bidirectional ordering work across style boundaries. The renderer
treats peer text as literal and applies only the validated style ranges.

[Game fonts](../src/game_font.c) are local presentation assets. Each scalable
family has a private Fontconfig configuration and Pango font map. The map
keeps the checked game files open so FreeType can reopen them through Linux
`/proc/self/fd` during lazy shaping. Pixel fonts use a PNG mask and Pango shape
attributes for cell advances. A Cairo callback paints each cell with nearest
sampling. Both paths use the same layout, selection and texture cache as
installed fonts. Neither path changes the replicated world texture catalog.

**Gameplay and views.** At the start of a host tick,
[gameplay callbacks](../LUA.md#gameplay-callbacks) see the previous completed
state, including completed chunks and pieces in sleeping storage. Copy only
the data Lua requests. Enumerating chunks returns origins so a single cell
lookup never requires copying the whole map. On clients use the stream's live rectangle,
loading flag, composite cells and visible prop masks. Keep prefetched tiles out
of queries because they can be stale. Invoke client callbacks after decoding
each view, independently of rendering and prediction.

Explicit Lua chunk requests use the regular load schedule. Route
completed terrain to its grid or sleeping storage, where Lua can read it before
a grid moves over it. The client receives terrain through its camera stream.

Carry lobby membership in one byte per view, separately from nearby avatars,
and one byte per scripted recording tick. This includes spectators. Compare
consecutive masks in slot order. A lost control sample or a change in camera
cannot disconnect a member. Clients submit only local actions through the
regular movement sampler and numbered tap queue.

Deliver startup, membership changes, client messages, pending prop
events, due timers and the tick callback in that order. Lua edits the working
frame, stages zone edits and queues one final character change per slot.
Partition the grids using the requested positions and active zones. Record
the original samples and acknowledge their original action numbers. Replay
runs the same Lua transformation once. Commit up to 256 commands in order
after successful callbacks and before player edits. Use the existing transfer
accounting for material edits. Apply a center force as a single impulse over
1/60 second even if the solver needs multiple substeps. Identify scripted
pieces by tick and command order. The principal fragment inherits the instance
ID across grid changes and sleeping storage. References to other pieces name a
solver and piece for one tick, before partitioning can reassign those IDs.

### Lua timer cost

A per-game [timing wheel](../src/timers.c) uses 1,024 buckets
indexed by the low bits of the absolute deadline. Each has a lower bound on
its earliest deadline. On an idle tick check one bucket, without entering Lua
for timers. On a due tick scan only that bucket, retaining future revolutions
and moving due entries into a FIFO queue. Cancellation unlinks in constant
time, including from the ready queue. Cancelling the minimum can cause one
early scan. Scheduling takes amortized constant time. Repeats reuse the entry
and Lua registry reference. Requeue before invocation so a callback can cancel
itself. A serial and slot index fit in a 53-bit Lua number and distinguish
reused slots. No pointers into the growing pool survive a callback.

The [C benchmark](../experiments/timers.c) compares the wheel with a binary
deadline heap ordered by insertion for ties. Both run in the same executable
with GCC at `-O2`. The heap omits cancellation indexing. The benchmark excludes
setup, Lua calls and game simulation. One local `make bench-timers` run measured
these mean costs. They are observations on this machine.

| Repeating timers | Period in ticks | Wheel per tick | Heap per tick |
|---|---:|---:|---:|
| 0 | — | 0.95 ns | 0.22 ns |
| 50,000 beyond the measurement window | 20,000,000 | 0.89 ns | 0.23 ns |
| 1 | 5 | 3.43 ns | 0.27 ns |
| 10,000 together | 5 | 16.89 µs | 61.56 µs |
| 10,000 together | 300 | 0.30 µs | 1.03 µs |

The heap wins at very low firing rates. The wheel keeps idle checks small and
reduces the cost of periodic bursts. Long timers sharing a bucket with a due
timer add work on that visit. Arbitrary closures remain local to the Lua VM.
Reject checkpoint capture and restore with pending timers. When the last
timer leaves the wheel, restart slot allocation at one and keep the serial.
Saving this serial alongside the lobby mask, script bytes and events keeps
future timer IDs identical after restore and prevents reuse of stale IDs.

### Lua replay requirements

Replay requires the same engine build and exactly the same Lua code as
the recording, including all generator modules. The recording header checks
the declared rules revision, initial layer parameters, selected image pixels,
map groups and placement rules.
Lua source lives in the game directory. Frame verification includes explicit
script state, the public replica, lobby membership, active zones, zone and
timer serials, live timer count, pending prop events and
[Lua messages](#lua-messages). Keep gameplay scripts independent of wall time,
viewport and table iteration order. A future world save must include persistent script state
and any pending events.

## 5. Pixels, rigid bodies and tick order

### Seed hierarchy

A new host or solo game uses the unsigned 64-bit seed from
[the command line](../README.md#run), then the game's default if no option was
given, and finally Linux `getrandom` if both are absent. The recording header
stores it in little-endian order. The checkpoint owner keeps it alongside
the checkpoint. Initialization and restore call [seed_systems](../src/seed.c)
to derive the same immutable system and rule seeds. Split simulation grids
share these values by copy. Each scripted station instead derives a local
root from the regions seed and the station's signed page origin.

Use [seed.h](../src/seed.h) for every new random choice. `seed_word(parent, i)`
returns draw i of SplitMix64 directly using unsigned arithmetic modulo 2⁶⁴.
The same operation derives a child seed. A draw costs a fixed number of
integer operations, including for a large index. There is no shared cursor
to synchronize or save. A single advancing generator would make later draws
depend on which jobs finished first.

The [demo script](../demos/default/init.lua) derives its texture seed from child 0
of the world's visual art seed (child 4). Its children 1 through 5 drive
grain, peaks, surface detail, stars and trees respectively. Child 1 of the
visual art seed drives the explosion frames. Lua supplies the colors and
geometry. `rng.random_grid` samples coordinate draws in batches and returns
byte strings. The explosion uses the low 32 bits of each draw for its edges,
ring gaps and smoke. The other textures use all 64 bits.

- Give each system a permanent numeric ID under the game seed. Assign
  separate child IDs to unrelated rules or feature types. Keep existing
  IDs fixed when adding siblings. Cache frequently used seeds at startup.
- For a map feature, use `seed_xy` on its type seed and canonical world
  anchor. The low 32 bits hold x and the high 32 hold y, each converted
  to unsigned. Use the same anchor for every chunk of a structure.
- Pass the resulting seed to the generator. Use local coordinates and
  stable draw indices inside it. Keep placement separate. For example,
  the [demo](../demos/default/map/terrain.lua) computes
  `rng.seed_xy(rng.seed_word(map_seed, 1), x, y)` at the western
  castle's top-left cell. Save this decimal seed and pass it to the
  [castle generator](../demos/default/map/castle.lua) at a new origin to reproduce
  the same cells and wall art. The [relocation test](../tests/seed.c)
  demonstrates this across two games.
- For simulation events, use `seed_event(rule, tick, key)` with a stable
  cell, piece or player key. Use world coordinates across grid shifts.
  Include event order only when it is part of the rule. Keep discovery
  order, worker identity, display timing and camera position out of the
  inputs. Use separate visual seeds for generated art and viewer effects.

A seed recreates pristine content under the same rules. Live edits, collisions
and delivery ticks still depend on the session. Test reordered requests and
restores, and bump the rules revision in `sim_fingerprint` when changing
generation or simulation results.

### Data and update rules

Use signed world-cell coordinates with explicit floor division and positive local remainders. For example, x = −1 belongs to tile −1 at local x = 63. Start with a compact array per tile and one static material table. A four-byte trial cell has an 8-bit material, 8-bit flags, 8-bit temperature bucket and 8-bit material-specific life or fuel. Widen only the field that needs it. Use explicit byte order in files and hashes. Optional hot fields can live in separate arrays.

| Representation | Owns actual material | Derived or temporary storage |
|---|---|---|
| Static terrain and loose cells | Tile array, one cell per coordinate | Dirty rectangles, material lookup tables, tick-local visited flags |
| Fast droplets, sparks and debris | Sparse records with stable ID, material, fixed-point position, velocity and remaining life | Swept grid traversal and proposed deposit positions |
| Rigid piece | Local material mask, stable ID and generation, pose, velocity, topology version and solver state | Raster occupancy mapping world cells to body ID and local pixel, mesh and render cache |
| Actor | Stable ID, controller state, velocity, health and status | Render state, input samples and cosmetic effects |

A material unit has **one owner**. Moving a droplet out of the grid clears its old cell. Rasterizing a body creates coverage information. It does not mint grid mass. Keep explicit counters for material added, converted, removed and displaced. Reset frame-local marks on every tick or use an epoch that cannot alias a sleeping tile on wrap. If skipping a dirty rectangle can change a future decision, that scheduling state must survive a restore.

### One canonical tick

1. **Fix the work set.** Resolve queued wakeups, deterministic active regions, staged page activations and sorted player actions. Take all inputs in the host’s declared order. Resolve simultaneous writes by a documented rule, e.g. first successful claim wins. Use previous confirmed body coverage for picking.
2. **Apply edits.** Convert brush commands and explosions into clipped integer spans. A hit on a body maps to a local mask coordinate. Deduplicate multiple world hits on a single local pixel. Collect split requests. Queue secondary chains for the following tick in stable order to bound recursion.
3. **Repair topology before it is used.** Split cut masks by four-neighbor connectivity. Mark terrain tiles whose load-bearing bits changed, including adjacent seams. Replace stale occupancy with coverage of the edited masks at the old poses. Store changes produced later in this tick that require another topology pass in an explicit next-tick queue.
4. **Run cells.** Treat old body coverage as blocking while ordinary materials move. Scan solids and liquids bottom-up, gases top-down, with an alternating horizontal sweep. Move or swap exactly once, tagging both endpoints. Evaluate reactions in a specified pass, with deterministic conflict reduction. A continuing fire or timer must stay awake even if its picture is unchanged.
5. **Couple to bodies.** Refresh required terrain colliders from the current solid field near swept body bounds. Sum drag, buoyancy and impact contributions in stable order. Advance Box2D once at fixed dt and fixed substep count. Rasterize new coverage. Displace newly covered loose cells into free neighbors or ballistic records. Keep static terrain intact on numerical overlap, record a diagnostic and resolve through collision handling.
6. **Advance existing particles.** Trace a segment through crossed cells to avoid tunneling. Deposit at the last valid free cell, with stable ID order for collisions. Retain a blocked particle for a bounded retry and then use a specified fallback, such as a deterministic nearest-free search or a persistent spill queue. Start newly emitted particles next tick.
7. **Commit.** Apply actor consequences, emit sorted events, close dirty sets and store all deferred work. Compute the digest before publishing. The host’s script layer may now read the completed result.

The old coverage layer in step 4 is a proposed simplification of Purho’s lift-and-reinsert sequence. It prevents artificial leakage through stationary bodies. Test splashes, thin walls, rotating pieces and transient coverage holes. Keep visual interpolation out of collision queries.

### Rigid bodies in a pixel world

Use a pinned [Box2D C release](https://github.com/erincatto/box2d/releases) with the [3.2 snapshot API](https://box2d.org/documentation/group__snapshot.html) available for evaluation. Start with a single world and one solver worker. Choose a fixed world scale, e.g. 16 cells per metre, and test the minimum viable feature size. Route tiny components into particles. The first prototype needs a rectangle and a cut through its middle. Merged rectangles are simple collision shapes for this case.

- **Fracture.** Flood-fill the remaining local mask. Order components by their first occupied local coordinate. Retain the old ID on the largest rooted piece if any, otherwise the largest piece, with a fixed tie-break. Assign other IDs monotonically. Recompute mass, centroid and inertia. A fragment starts with parent angular velocity and linear velocity `v_parent + ω × (centre_fragment − centre_parent)`, before any explicit impulse. Reattach or drop constraints by the surviving local anchor. Test material accounting and momentum separately.
- **General shapes.** Later trace contours with a fixed policy for diagonals and holes, simplify with a bounded tolerance, triangulate the filled region, then merge convex pieces within solver limits. Preserve the unsimplified material mask. Use neighbor samples and one owner per shared terrain edge. [Slow Rush’s contour experiments](https://www.slowrush.dev/news/bridging-physics-worlds/) show why this needs real collision tests.
- **Rasterization.** Use fixed rounding for quantized pose-to-grid conversion, cell-center tests and stable tie-breaks. Separate what the solver owns from what the grid samples. If several masks cover a cell, resolve coverage by stable ID and log penetration. Never resample an already rotated mask to produce its next pose.
- **Cache.** Invalidate terrain geometry on a changed solid bit, including support removed beneath sleeping bodies. Wake affected bodies. Keep a conservative fast-motion margin. Fire shading and moving water alone should not remesh terrain. Defer only geometry outside the reachable contact set.
- **Replay.** Solver object creation order, floating-point settings, contact callbacks, event reduction and all mesh inputs must match. Disable fast math and contraction, pin precision, test builds against saved traces and keep one worker initially. Read [Catto on determinism](https://box2d.org/posts/2024/08/determinism/) alongside the newer [recording and replay documentation](https://box2d.org/documentation/recording.html). The latter includes internal solver state and has layout restrictions. Treat its snapshot support as experimental. A position/velocity dump alone loses contact and sleep history.

### Making parallelism safe

Keep the serial world-row scan as the reference. For independent, bounded tasks on 64 × 64 tiles, consider four fixed phases indexed by `(floor_mod(tx, 2), floor_mod(ty, 2))`. Same-phase tile origins are at least 128 cells apart along one axis. A per-task footprint extended by up to 32 cells on each side is disjoint under half-open bounds. This applies to **all reads, writes and auxiliary memory**. A 32-cell move followed by another neighbor read may already exceed it. Connected water rows need separate scheduling.

Freeze the phase work list. Give each task private wakeup lists, dirty bounds, particle proposals and impact sums. Merge by tile and source ID at barriers. Avoid racing on packed flags, adjacent row words, allocator order or shared metadata. Large explosions are a separate span pass. Long travel uses the particle path. Random choices use a counter-based function of seed, tick, global position, rule ID and draw index. Specify unsigned overflow, fixed-point rounding and ties. Test 1, 2, 4 and 8 workers with shuffled job submission. Serial and parallel digests must agree.

## 6. Five cameras in one world

**Default playable world.** The host addresses chunks by signed tile
coordinates, using floor division on both axes. A local 50 × 18 tile grid
keeps the solver near zero and player positions within 16-bit subcell fields.
At a tick boundary the host moves that grid in whole tiles to follow the
players. If the group outgrows the grid, the host partitions along a gap
between players. Each chunk belongs to one grid. A cut applies only where
another grid covers the chunk. At a corner outside every partition's clipped
bounds, the first covering grid in partition order takes ownership. A distant
cut or a new player joining an unchanged grid leaves its solver intact.

After placing the player grids, cover [scripted zones](../LUA.md#keeping-world-zones-active)
in creation order. Scan each rectangle in tile row order. Reuse coverage
from earlier grids and allocate a grid at the first uncovered tile of each
run. Earlier grids keep ownership wherever the new grid overlaps them.
This lets one zone span several grids and many zones share a single grid.
Only additional grids with players need streamed snapshots. A player can
enter an existing zone without moving its grid. Capture a complete image on
arrival and release the snapshot when the last player leaves that grid.

Separate solvers have closed edges at the partition until the grids reunite.
When a viewport crosses the cut, the host copies the neighboring grid's visible
pixels, poses and grip anchors for that tick. Project the guarded view and
forecast into each overlapping grid before stepping any solver. Each grid
applies the part of a brush stroke that falls on its own installed cells.
A rigid prop must fit in one grid. A grab follows its prop across transfers
at the tick boundary and expires if the prop goes into cold storage.

**Loading the map.** Each world owns a synchronous [loader](../src/map_loader.c)
on the simulation thread. Lua configures an [ordered plan](../src/game_map.c)
on the host. A second interpreter would need copies of game state, asset
bindings and messages. The main thread can instead retain native images and
invoke a closure only for an explicitly scripted layer. The tradeoff is a
synchronous burst when many tiles come due. Large landmarks must fit the
game's tick and memory budgets.

The design draws on these references.

- The [Noita custom environment guide](https://noita.wiki.gg/wiki/Modding%3A_Making_a_custom_environment)
  and [world generation notes](https://noita.wiki.gg/wiki/World_generation)
  describe spatial biome selection and authored pixel scenes. Here the game
  selects regions with layer bounds, stamps a material palette from an image
  and can reserve a whole group for a special structure. One PNG also works
  as a complete level without a biome definition.
- [Noita's biome settings](https://noita.wiki.gg/wiki/Documentation%3A_Biome)
  describe noisy borders and terrain that extends into a neighboring biome.
  In Depths, overlapping regions taper their noise thresholds near the edges.
  Apply both regions' rock and ore layers before carving either set of caves
  so a tunnel can cross the boundary. Two [passage stencils](../demos/depths/landmarks.lua)
  join the Mint to the reef and foundry even when noise would seal the exits.
  The [demo test](../tests/demos.c) checks that the player fits along an open
  route between all four landmarks.
- Henrik Kniberg's [Minecraft terrain generation talk](https://www.youtube.com/watch?v=CSa5O6knuwI)
  illustrates combining continuous fields to shape surfaces and caves.
  [Depths](../demos/depths/world.lua) reuses a field at multiple thresholds
  to form mineral bands around cavities and uses separate seeds for deposits.
- The [PCG textbook chapter on constructive generation](https://www.pcgbook.com/chapter03.pdf)
  discusses connected rooms and reusable local layouts. Here each room
  derives its own dimensions and shares the shaft decision with its vertical
  neighbor. Horizontal passages meet at the same height in every column.
  This gives random access without having to construct a global dungeon graph.

[Native generators](../src/terrain.c) sample signed world coordinates with
floor division. Integer smoothstep weights interpolate heights per column
and cave noise per lattice square. A building samples one plot seed for
its width, floors and chimney. Clip writes to each 64 × 64 chunk. Use
64-bit exclusive ends so a region can include the last signed cell.
A chunk starts empty. Each layer sees the preceding results. The native
image path reads only intersecting spans from an immutable indexed image
and maps each nonzero byte to a material. A Lua layer's filter selects a
whole chunk or group. Its [borrowed handle](../src/game_chunk.c) expires
even if a script saves it and raises an error.

A reservoir samples the bed at the current column and its two neighbors,
even across a tile seam. Extending the rock below all three elevations
closes diagonal paths through steep banks. Sand replaces the bottom part
of the fill. Both sand and water enter the usual simulation on installation.
[Depths](../demos/depths/world.lua) surrounds the lining with local stone
and uses nested noise thresholds to enclose dry sand veins in sandstone.

The native scatter layer samples at most twelve columns per selected tile
and checks the full footprint only at potential floors. Keeping the prop
and its support in one tile avoids generating neighbors to check clearance.
An accepted placement uses the same detached piece queue and installation
checks as a scripted spawn. The plan owns a copy of each definition and
retains its images until the plan is replaced or closed.

Registration builds a temporary plan, validates it under a protected call
and publishes it only on success. Loaders borrow a stable source. Group
boundaries stay fixed after setup, so a scheduled group retains its identity
across replacements. The plan in force on the due tick supplies every new
tile. Loaded and sleeping chunks retain their cells, paint and placements.
For fixed-room checkpoints save the pending pieces with their masks and
art. Restore deadlines from elapsed ages without calling the generator.
The VM and active layer plan remain local to the game instance.

**Performance review.** The design review identified per-pixel sampling,
idle allocation, repeated callbacks on restore and the order of grid moves
as the main risks. The loader retains its pending array, skips idle work
and allocates only due chunks. The implementation review found unnecessary
noise passes where one biome covered another. Depths limits overlap to the
transition zones. A cave layer with `fade` computes one threshold per row and
column in edge tiles. Use the smaller value for each cell. Interior tiles
keep the uniform threshold and the fast fill for entire lattice squares.
The default game's
[authored strokes](../demos/default/map/room.lua) compile to native fills.
Bounding boxes for runs of 32 consecutive layers let the engine skip distant
strokes while keeping drawing order. The initial rules hash reads only the
selected pixels of an atlas crop. A game with no layers or groups skips
the initial batch allocation.

Run `make bench-map` to repeat the same batches 101 times. On an i7-12800H
with GCC `-O2 -g`, one local run measured p50/p99 of 0.52/0.56 ms for a
14-tile deep cave strip, 0.46/0.57 ms for the 12-tile dungeon landmark and
0.98/1.56 ms for the 50-tile western castle. The 182-tile starting area took
1.07/1.44 ms in the default game and 2.30/2.56 ms in Depths. These timings
include generation, allocation and disposal. Configuration, installation,
simulation, networking and rendering are outside the measurement.

Capture new requests before moving grids, then generate due chunks and route
by current ownership. The earliest member due satisfies all pending requests
for a disjoint group. Independent tiles keep request order. Groups follow
in declaration order, with row-major tiles and one call per matching Lua
layer. Startup installs all in-grid members and retains outliers for sleeping
storage. A failure discards the batch and stops the session. The
[loader tests](../tests/map_loader.c) cover groups and delayed delivery.
The [generator tests](../tests/generator.c) exercise replacement, image
crops, prop ownership and failures.

An edited chunk takes precedence over any duplicate. Off-grid arrivals wait
in the sleeping table until their first installation. Lua can query them there,
so replay verification includes their coordinates, materials and pending props
on arrival. Mixing each accepted chunk into the history once in delivery order
keeps the cost independent of how much terrain is already asleep.

Store evicted material as one byte for a uniform chunk or a full plane
otherwise. Store a wall plane only if the chunk contains art. Both planes
can be restored without generation.

Detached prop masks, poses, velocities, grip targets and drops travel between
local solvers through the same session. The host rebuilds collision geometry
on transfer.

Project each participating player's guarded footprint one second ahead using
the horizontal controls and vertical velocity or flight controls. Also request
one tile in every direction around the union of active tiles, including tool
targets, grace and swept props. That margin covers two ticks at the prop speed
limit even after a turn. Prefetching alone does not advance a tile's simulation.

One byte per tile tracks loading independently of activity. A value of 255
means unrequested, zero means installed and values 1 through 254 count the
age of a pending request starting at one and saturating at 254. Normal requests
arrive after two ticks. With `--slow-chunks` the default game starts with
only the tanks and the loader samples a delay of 180 through 240 ticks
from the map delay seed and stable tile position. Live play and replay
advance the same schedule once per simulation tick.

Until installation, the host closes the tile to movement, transfers and
editing. A temporary solid collider holds props. The streamed view uses rock
with a reserved texture index so clients predict the same boundary. At the
start of a tick, install completed tiles in row-major order, wake newly opened
seams even for empty tiles, and resolve conflicts before computing activity.
Live material and prop pixels take priority. Move a buried avatar to the
nearest clear pose within 64 cells by Manhattan distance, breaking ties by
row then column. If no pose fits, carve an opening through newly imported
terrain. Move the opening if necessary to preserve live edits. Try each
map prop once, in row-major anchor tile order and then generation order,
when its whole footprint is available in a single grid. Unresolved pieces
travel with the anchor tile through sleep and grid splits. Consume the
piece on the first attempt, including occupied placements. This lets a
boat spanning two grids appear on reunion and keeps a removed boat from
reappearing. The [map tests](../tests/map.c) exercise these cases,
including a stopped body resuming after the boundary opens.

Before each tick, build a 640 × 384 simulation area from each participating
player's committed position. Add 128 cells on all four sides, round outward
to 64 × 64 tiles and combine the rectangles with physical tool targets.
Project each scripted rectangle into every intersecting grid, rounding outward
to tiles without a view margin. Overlapping tiles advance once. Delayed
cosmetic strokes can recolor paused surfaces without advancing timers or
waking the solver. Retain off-grid paint endpoints up to the full guarded
width or height plus the brush radius so a single drag across the widest
or tallest crop can paint through a grid cut.

A resident tile stays active for 120 ticks after its last player or zone leaves.
Grids no longer needed for coverage can freeze immediately. The digest and
checkpoint include one countdown byte per tile in row-major order. The script
state also records zone IDs, bounds and the last issued ID for replay verification
and fixed-room checkpoints. The first edit in a tick copies the committed list.
Use the edited list for grid selection and activation, then commit it only after
all grids and their damage handlers succeed.
The [activity test](../tests/activity.c) checks horizontal and vertical splits,
a join during the countdown and a second join with a moving prop already paused.

Close paused edges to material transfers and wake settled rows when the
boundary moves. Suspend particle motion and reactions in paused tiles.
Extend each tick's active set over the full swept bounds of intersecting
props, including connected stacks. A rooted fir occupies just its standing
width. Reserve fall space when a cut or expiring fire pixel can detach its
crown. These extensions do not restart the countdown. Disable distant bodies in the solver and save their velocities
until reactivation. There is no catch-up on return. The global tick keeps
advancing for all active regions.

Fit the view and its 48 cells of top and bottom bars to the drawable aspect
ratio. Solve for the width with a target world area of 640 × 384 cells, then
round the width and corresponding height to whole cells. Limit the centered
crop to the guarded activity rectangle. This covers 384 × 640 through 896 × 274
without changing simulation or terrain generation based on display state.
Use uniform scaling with letterboxing beyond these limits. Scripted region
stations have a fixed source crop and keep the reference shape.

Each window can hold a fixed world center or follow a character by slot.
A fixed center moves immediately when Lua changes it. Following uses the
displayed verified pose, with prediction for the stream client's own character.
An empty target slot temporarily restores the default view. The
[viewer](../src/motion.c) advances its 65 ms camera easing by displayed
ticks, assuming linear motion between samples when a draw skips ticks.
It keeps the camera in world coordinates across grid changes and subtracts
it from each subcell position before rounding. A small rounding margin
prevents contact jitter from flipping a sprite between adjacent pixels.
Walking requires directional input so a prop can carry an idle rider.
The [motion tests](../tests/motion.c) cover skipped and repeated draws,
grid changes and intermittent footing.

The [minimap](../src/minimap.c) keeps a sparse history per viewer, indexed
by signed world tile coordinates. Each tile intersecting the displayed crop
contributes the center material of each 8 × 8 cell block. The viewer skips
loading placeholders, props, airborne drops and transient effects. It reads
the displayed snapshot or live stream tiles so prefetched chunks and other
players' views cannot reveal terrain. Leaving a tile freezes its 64 samples
until the viewer sees it again, even after a grid shift or stream eviction.

The viewer rebuilds the 160 × 96 pixel canvas when the map scrolls by a pixel,
the visible tile bounds change or new samples change a tile. Hidden maps
continue collecting samples without rendering. Player markers and viewport
corners draw separately, using the displayed tick's positions across grids.
The [minimap tests](../tests/minimap.c) cover exploration, overlays and
redraws. The [frontier tests](../tests/frontier.c) cover split views, signed
limits, return travel and replay.

Resolve input against the last presented view before queuing a stamp.
A stationary held brush follows the scrolling terrain. The frame contains
world coordinates, so retries, late joins and replays need no camera state.
The [travel test](../tests/travel.c) walks the entire route in both directions
while a second player stays at the tank. Replay follows the first character
with input so a headless host can record a distant guest's journey. Without
input, replay follows the first character in slot order.

**Simulation activity and camera visibility are separate.** The host derives activity from the same committed player positions and scheduled effects. Camera shake, monitor resolution, zoom, packet arrival and how fast the local disk loads are irrelevant to physics.

1. Give each player a fixed simulation footprint with a guard band. Start with a tile-aligned 10 × 6 tile core and two tiles on each side. If a freely moving view straddles one more tile, reserve it or reduce the guaranteed visible area. The guard must cover the remaining camera offset, motion before the next activation and the longest permitted interaction. Add explicit swept paths for exceptional fast effects.
2. Union all footprints, pending transfers, material fronts still allowed to run and reachable body bounds. Deduplicate by global tile coordinate. Assign no player ownership. A body that spans three tiles is still one object stepped once. Splitting and rejoining player groups simply changes this union.
3. Use a resident 512 × 512 page as an optional storage unit containing 8 × 8 simulation tiles. Generate pristine pages from a versioned coordinate seed. Store changed pages in a keyed backing store with a revision and digest. Begin with a finite resident map. For huge coordinates, evaluate [Box2D large-world support](https://box2d.org/documentation/large-worlds.html) before adding multiple solver worlds.
4. Wake the destination **before** a transfer across an active edge. For an unloaded page, stage its data and schedule an activation frame once ready. Hold the crossing consistently until activation. Never treat one machine’s missing data as empty cells. Large teleports use a ready barrier. Regular motion should prefetch well in advance.
5. Keep abandoned hot tiles awake for a fixed grace period, e.g. 120 ticks. Sleep settled material immediately when safe. Beyond the grace period, freeze complete interactions together at a deterministic boundary, including pending particles and body dependencies. Close the frozen frontier to transfers until woken. Persist timers as remaining duration. A spreading fire can pause far away. Make this visible in the debug overlay. If uninterrupted off-screen propagation is required, benchmark an explicit additional frontier budget.
6. Use the same deterministic priority and tie-break for optional distant work on every peer. Never throttle a particular replica’s nearby fire to save its frame rate. If the mandatory union cannot fit, fail the capacity test and change the architecture or a globally negotiated setting.

**Capacity arithmetic.** One 14 × 10 tile footprint is 573,440 cells. Five disjoint footprints are 700 tiles or 2,867,200 cells. A four-byte array costs 10.94 MiB, an eight-byte array 21.88 MiB. A full sweep at 60 Hz is 172 million cell visits/s. This excludes padding for resident pages, extra activity, sparse records, solver data and history. A 512² page at four bytes per cell is 1 MiB. Even two identical active arrays can understate total memory substantially. Count active cells, touched cells, loaded bytes and checkpoint bytes separately.

### Future on-disk world saves

The host currently keeps frozen world data in memory. A [later milestone](pixelfall-plan.md#persist-cold-chunks-on-disk)
will let it flush chunks that have stayed cold for a long time to the world
save and read them back on demand. Freezing pauses simulation. Moving a frozen
chunk between memory and disk leaves its simulation state unchanged.

Index saved chunks by signed coordinates and revision. Preserve edits, remaining
timers, prop masks and state, pending placements and their asset dependencies.
Use save-local references to exact asset versions. Store generated assets as
bytes or as reproducible recipes with a pinned generator version. Runtime
handles and render slots can then be recycled while a chunk is on disk.

Write an immutable revision off the simulation thread. Release its in-memory
copy only after the chunk and its dependencies are durably committed. If the
chunk wakes during a write, a late completion must leave newer edits intact.
On demand, load the latest saved revision before considering generation.
Validate it, rebuild runtime handles and install it at the usual tick boundary.
Keep the boundary closed while loading and record the accepted delivery tick
for replay. Report a failed read of saved edits instead of regenerating terrain.

### Five-player trace

[Run the traces](../README.md#split-and-reunite-five-players) with a 60 Hz
host supplying all five scripted slots. The host waits for four connections
before advancing. Each client receives its own pre-cropped 10 × 6 tile view
in station coordinates. The camera follows the assigned slot, including
during teleports and the approach to the central walkway. These read-only
views need no prediction or extra tile ring. Only the host loads cold pages,
runs the solver and reports simulation timing. File recording is unavailable
for these traces.

**Storage and activation.** [Regions](../src/regions.c) indexes 64 × 64
tiles by signed coordinate, using floor division on both axes. A sparse
ordered list holds populated 10 × 6 tile pages. This page size reuses the
room solver, pressure search and checkpoint codec. Page origins are stable
through travel and eviction. The pair of page origin and local piece ID
identifies a body. Each room contains a bounded Box2D world. The scripted
crossings between pages are walking on the central approaches and draining
liquid into catch basins. General rigid migration across solver worlds is
outside this trace.

At each sealed tick, apply scheduled teleports and union the 14 × 10
footprints around committed player centers. This includes a two-tile guard
around each 10 × 6 camera. Empty gaps cost no cell storage. Activating part
of a populated page keeps its connected pressure, collider, particle and
body state together. Give each walker a separate starting position on a
shared flat strip. Transfer the body to the room once the entire collider
is inside, preserving both velocity components across the handoff. A drain
wakes and loads its destination before removing liquid. A reserved drop lands after the basin
step so it cannot move twice. The verified view crops the selected slot's
camera, with no effect on the work list.

**Sleep.** Each changed cell widens a one-row dirty rectangle for the
current and next sweep. Check gravity within a one-cell halo and retry
delayed swaps. Keep whole connected rows for lateral supply. Check
possible pressure starts independently using liquid and solid row masks.
Include both old and new prop coverage so a removed support wakes the pool.
A restored page starts fully dirty. The counters distinguish distinct grid
addresses written, cell visits in the five scan passes and terrain tiles
rebuilt. A sleeping tile has no scan visits in that tick. Timers, pressure
searches, reactions and the solver can still wake it.

After 120 unattended ticks, freeze the local clock and save the page with
the local checkpoint row encoding. Keep the seed and digest alongside
the checkpoint so the global hash can include a frozen page directly.
Loading blocks the host at the scheduled tick until it verifies the
restored digest. Allocation or verification failure stops
the session. The global hash folds page keys, grace deadlines and page
digests in row order, including frozen pages. It also covers player
locations, including walkers on the approaches. Disk timing, residency
and the camera are excluded.

**Evidence.** The [CPU test](../tests/regions.c) checks every tick against
a fully scanned, resident copy. The players start together, split 2 + 3 at
tick 85, occupy 700 distinct tiles at tick 169 and leave an ignited room
after tick 420. It freezes at 541, wakes remotely at 651 and receives its
player again at 701. At 785 the two guards meet at x = 0. A beam spans
the boundary and water crosses a tile corner. Both groups walk onto the
same platform, pass through each other and end with a combined footprint of
150 tiles. The test checks the original edits, fire lifetimes,
body masks, wall colors, spill conservation, player ownership and camera
independence. At tick 1,092 of the headless travel trace, the eight frozen
page buffers occupied 3.15 MB with row encoding and 61.88 MB with full
grids. These are the sums of the allocations' usable sizes, excluding active
worlds and scratch space.

This headless CPU measurement used 10 × 6 tile station arrays, the i7-12800H's
eight efficiency cores (`taskset -c 12-19`), GCC 16.2.0, `-O2 -g`, serial
Box2D 3.2.0 and seed 57017. Times are milliseconds per tick and include frame
application, simulation, hashing and local view extraction.

| Workload | Ticks | p50 | p95 | p99 | Maximum |
|---|---:|---:|---:|---:|---:|
| Shared, one process | 840 | 0.756 | 1.207 | 1.258 | 2.225 |
| Split, one process | 840 | 3.655 | 5.226 | 5.475 | 8.898 |

The local p99 stayed under 12 ms with one worker, so the parallel scheduling
experiment remains conditional. Run `make bench-regions` and `make test-regions`
to measure streamed views over loopback. Repeat on the intended hardware for
LAN qualification.


## 7. Wire protocol, playout and recovery

### Authority and input

Use a star with a listen server and up to four remote peers. Direct IP and port are sufficient. Start with [ENet](https://github.com/lsalzman/enet) and its [independently sequenced channels](https://github.com/lsalzman/enet/blob/master/docs/design.dox). No encryption, matchmaking, accounts, host migration or relay are in scope. On host departure, end the session cleanly. Check packet sizes, tick ranges, IDs, counts and decompressed lengths even on a trusted network.

The [current wire contract](#current-wire-contract) and [view format](#streaming-a-local-view)
describe the messages. All integers use explicit little-endian encoding.

| Channel | Messages | Delivery |
|---|---|---|
| Control | HELLO, WINDOW, WINDOW_GAME, WINDOW_ACK, COMPRESSED_ACK, END | Reliable and ordered. The host queues the final view before END. |
| Input | SAMPLE with a monotonically increasing sequence and one player input | Unreliable and sequenced. Retry the oldest unconfirmed action with fresh movement. |
| Assets | TEXTURE_REQUEST, TEXTURE_DATA, TEXTURE_RETIRE, TEXTURE_ACK | Reliable and ordered independently of control. |

The host rejects mismatched game names and incompatible scripts before sending
a baseline. It can skip unsent ticks independently per connection. Each
receiver applies all queued deltas in order. A missing fragment delays that
viewer while ENet retransmits.
A client holding an invalid update keeps its last complete view and exits.
Reconnecting establishes a new baseline and resets input sequences.

### A concrete collision between inputs

At tick 419 the beam straddles x = 63 and 64, a tile seam. Player two cuts the only pixel connecting its two halves at x = 63. Player four ignites the same pixel. The host accepts both attempts in slot order for tick 420. The cut removes the connection. Ignition sees air and has no effect. The fracture pass creates two pieces once. The solver steps them, displaced water enters the droplet queue and the host hashes the resulting state.

If a viewer has three outstanding windows at tick 420, the host can
skip sending that tick. Its next delta includes the resulting fracture and
the cumulative action acknowledgment. A repeated cut with the same action ID
causes no second edit. The recording preserves the complete tick sequence.

**Verification.** Compare the host and replay digest at every recorded tick.
For a streamed view, compare the composited grid, textures, masks, players
and tool poses with the host at that same tick. A viewer has no global hash.

## 8. Failure modes and alternatives

These design alternatives cover failure modes in command-based replication.

| Failed experiment | First action | Larger change only if required |
|---|---|---|
| Same replay, different results | Find the first differing phase. Check a missing wakeup, unordered iteration, RNG consumption, float settings, collider order or ID reuse. | If isolated to the solver, adopt the host-owned rigid bridge below. |
| Only separated players miss deadlines | Profile active counts, tile cost, hash time, contact rebuilds and actor update time. Exploit disjoint jobs and sleep. | Move to regional replicas if the host can still simulate the union. |
| Host also misses the five-region budget | Reduce unnecessary work, simplify contacts, bound far-off activity and test the revised workload. | Negotiate a lower common tick rate or smaller activity radius openly. Moving work off clients alone cannot fix host overload. |
| Correct hashes but visible freezes | Plot arrival slack, burst lengths, airtime, queue delay and solver spikes. Pace repairs, send inputs ahead of digest and tune the playout buffer. | Add limited presentation prediction. Full rollback needs measured save, restore and replay headroom. |
| Frequent giant frames | Replace per-cell script edits with compact typed operations, pre-stage new masks, inspect one-shot retries. | Compare a budgeted state stream for the affected subsystem. |

### Escape route A · Host-owned rigid solver

Keep the exact integer grid on every replica. Run Box2D only on the host. At the defined coupling barrier the host produces an ordered record of every grid-relevant body change, including topology version, mask edits or split membership, quantized pose, occupancy conflict consequences and impulses or ejection decisions that clients cannot derive. Feed the host grid through **the same encoded and decoded records**. Include previous pose and velocities when a swept interaction depends on them. Clients cannot use interpolated geometry for any material decision.

Choose one producer for each consequence. If identical stamped poses and masks derive displaced cells deterministically, omit the explicit displacement list. Otherwise transmit it and disable local derivation. Remove private solver internals from the shared digest and keep them in the host save. At 100 changed bodies × 24 bytes × 60 Hz × 4 clients the raw motion alone is 4.61 Mbit/s before redundancy, masks and bursts. Treat this as a budget test. Pose deltas, sleep and compact IDs matter.

### Escape route B · Regional replication

If only clients fail the CPU test, keep the host authoritative over all active tiles. First partition only **provably isolated** groups. A closed simulation island here means no cross-boundary reads, writes, sweeps, pending effects or interacting bodies during the guaranteed interval. Each subscriber receives the entire island’s checkpoint, commands and hashes. Unsubscribed regions continue on the host. Keep global effects and player metadata in a separate ordered stream.

Before islands can interact, prefetch their union at a common tick and replay to a scheduled merge barrier. A body crossing the seam, fast particle or remote terrain operation invalidates isolation. Guard width must cover maximum propagation over the preload interval plus the read halo. For unbounded operations schedule a barrier or deliver exact host state. If preparation fails, hold the crossing coherently. Camera cropping alone is incorrect for a continuous fluid.

**Decision.** Stream the host's visible state. Keep deterministic command
replay for local verification. Repeat busy-scene bandwidth and latency
measurements before setting LAN capacity limits.

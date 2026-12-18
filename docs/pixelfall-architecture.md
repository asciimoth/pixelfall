# pixelfall
## Architecture for a shared, destructible pixel world

**Decision record · 16 December 2026 · Experimental C17 engine · 2–5 players on a trusted LAN**

The experimental [streaming mode](#streaming-a-local-view) now tests a bounded
client alongside the original command protocol described below.

Start with **one listen server that seals a command frame for each 60 Hz tick**. The host plays too. Each machine runs the same CPU simulation of the union of active regions. The host sends the decisions that enter the simulation, plus a digest of the result. Clients verify each tick before showing it. Terrain snapshots are for startup and recovery. Render only the local view.

The first playable test is a room with a water tank, burning supports and a cuttable beam. Two people work on it at once. Both must see the beam split, the same fragments fall, the same water escape and the same exit open. Then put all five players in separate rooms, keep every room busy, and bring everyone back together. This second test determines whether the architecture survives.

**Main risk.** The slowest participating CPU has to simulate all five active areas. A second risk is one inconsistent rigid contact contaminating thousands of subsequent cell moves. Test both before developing an engine framework. If either fails, there are two different fallbacks in §8.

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

The companion **pixelfall-plan.md** is an ordered build checklist. **pixelfall-probe.c** reproduces the synthetic experiments in §3.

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
| Host sends visible state and deltas | Area changed, update rate, client count and entropy | Fire, water and debris move at once. Bursts arrive precisely when the deadline is tightest. | Keep a measured fallback for constrained views and a checkpoint codec. |
| Every peer waits for every input | Small input stream, slowest peer’s delivery time | One missing packet stalls everyone. | Centralize final input selection. |
| **Host seals commands, peers replay** | Inputs, external decisions, sum of active CPU work on each peer | A slow client falls behind. Any nondeterministic branch can spread. | **First experiment.** Fixed playout delay and mandatory digest checks. |
| Predict and roll back the whole world | Dirty history, rollback depth and mistake frequency | A correction during collapse pays for multiple expensive ticks and solver restores. | Defer until real LAN latency measurements justify it. |
| Peers own nearby areas | Ownership transitions, boundaries, shared contacts | Two players meet as a body spans regions. The engine must reconcile histories. | Avoid multiplayer ownership transfer. |

[Factorio’s server-selected inputs](https://factorio.com/blog/post/fff-147) are a strong model for letting the host advance through a late client. [Fiedler’s lockstep analysis](https://gafferongames.com/post/deterministic_lockstep/) motivates redundant small packets. [GGPO](https://github.com/pond3r/ggpo) and the Signs of Danger experiments show what speculative simulation buys when latency matters. On a LAN try two or three ticks of buffering before accepting the cost of frequent full-world replay.

**Why this contract works.** Let `S[t] = step(S[t−1], F[t])`. All machines start at the same verified state, then execute the same sealed frame once in order. If the step is deterministic, equality follows tick by tick. The digest detects a violation with high probability. It cannot create determinism, prove equality mathematically or guarantee delivery on time. No peer may infer a missing frame from a quiet network.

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

The playable prototype uses host-sealed commands and a single CPU worker.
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
scene and the measured CPU cost fits the one-room budget. Keep the compressed
grid for joining. Repeat on target machines before extrapolating to five regions.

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
across a shared edge. Only those tiles check for wood ignition. Keep the
staggered ignition cadence, water and oil contacts, prop ignition, and the
hearth's ember-to-air ignition in the same pass.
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

Each slot spawns on its first input. Neutral slots still simulate movement
and contact damage. A returning player resumes that slot. After heat, move each 6 × 10
player horizontally, then vertically, checking the leading edge against
rock, wood, sand and room bounds at every cell crossing. This lets players leave a
newly painted wall. A grounded walker can climb one cell per column on sand
or a rigid mask when the head and raised leading edge are clear. Check mask
coverage to distinguish a rotated prop from painted rock. When the trailing
foot leaves sand or a prop, follow a one-cell drop to keep contact. Larger
drops use gravity. In sixteenths of a cell per tick, walking speed is 24,
jump speed is 64 upward and gravity adds 4 up to 64 downward. Check support
on the updated grid for both jumping and landing. A landing hurts if the
player was already at terminal speed before gravity and still falls at that
speed with less than three cells submerged at touchdown. This keeps a level
jump safe without tracking fall distance. A hard landing, kick or prop strike
adds one point each. Fire or embers add one per tick. Damage saturates at
65,535. Each increase launches one blood drop from the player after the
particle pass. Seed, tick and slot determine its trajectory. Count it as both
added mass and an airborne unit.

Blood shares water's physical rules. Pressure, buoyancy and displacement
treat both colors as one liquid. When a prop pushes oil through a mixed
pool, move only the water and blood units that the oil displaces. Preserve
the other units along the pressure path in their original cells.

**Low-priority work.** Each work set has 64 stable job IDs. Repeated requests
set the same bit. A fixed budget selects a circular slice of the ready IDs,
then visits the selection in ascending order. The starting rank is the round
times the budget modulo the ready count. A stable set gets equal service.
Deriving the schedule from the tick and current grid keeps it reproducible
across machines and checkpoint restores without a persistent queue.

Every second tick after the particle pass, consider neighboring liquids of
equal density. Each pair belongs to the tile of its left or upper cell.
Check material counts within that tile and across its right and bottom edges
to find candidates. Freeze the ready set and select up to six tiles per pass.

Pair neighbors horizontally or vertically with even or odd starting positions.
These four phases visit every edge of a continuously scheduled tile once per
round. The seed and round vary the order. Each pair gets a one-in-four
chance to exchange its two material bytes. Disjoint pairs let each unit move
at most once per pass. They also prevent the direction of the scan from
favoring one side of the pool when several units want the same destination.
With 60 eligible tiles, each gets four passes every 80 ticks.

Record direct hits from airborne drops and from the striking pixels of
sweeping props before the solver displaces a connected patch of liquid.
Flag a row when blood enters a cell or a new rock or wood wall touches
blood on that row. At the end of the tick, sample up to four tiles and four
flagged rows per tile. Vary the starting rank by seed and tick so periodic
changes can reach every row. Check the four neighbors of each blood pixel
there, sharing the remaining stamp budget across tiles. Drop excess requests
at the tick boundary. This limits the grid search to 1,024 candidate cells
and leaves settled pools idle. All hits share a limit of 32 new stamps per
tick. Skip previously stained centers and failed private art allocations.
Each stamp covers the hit pixel and a speckled fringe up to three pixels away.
Sample noise at each target pixel in room coordinates for walls or original
local coordinates for props. Overlapping hits keep the same irregular edge.
Stains travel with wall and prop art in checkpoints and stay outside the digest.

**Liquid scan costs.** Track mobile and water-density counts per tile row.
Skip empty spans and full water rows whose possible destinations are blocked,
including diagonal paths across tile seams. A pressure search can start under
a solid ceiling, so check the row above and the tiles covered by the current
prop map. Rebuild that bitset each time the solver stamps the map. The full
scan checks the same schedule using raw material bytes.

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

The settled cases benefit most from skipping blocked rows. Under load, the
mixing budget trades slower diffusion in large pools for bounded work.

Water supports the bottom six cells of a player at rest. Measure immersion
after horizontal motion, counting the vertical overlap of each row with water
at three or more of the six column centers. Correct the depth by up to 24
subcells per tick. Allow a jump within 24 subcells of the target depth so a
player can jump as the gate drains. A jump keeps its upward impulse. The HUD
shows SWIM for an unsupported player immersed by at least three cells.
Diving disables buoyancy until released. A numbered flight toggle clears vertical
speed and switches between normal physics and direct movement at 24 subcells
per axis per tick. Flight ignores gravity and water, retaining collisions and
heat damage. With no direction held, the player hovers.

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
| 161 | Water in the fall area (250 ≤ x < 390, 516 ≤ y < 697) first peaks at 5,777 cells. |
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
| 81 | Fire spreads to 23 more pixels in the left fragment. |
| 92 | Both supports are erased while the fragments rotate in opposite directions. |
| 103 | The first water leaves the grid for a particle. The left mask is still burning. |
| 313 | All 15 water particles have landed. |
| 360 | Two remnants of the left side have 44 and 8 pixels. The right fragment retains 317 pixels. |

**Interactive props.** The first prop placement, kick that scatters loose
material or player damage opens the solver. A beam measures 8r × r cells
and a box measures r × r, with r from 1 to 16. A boat is an open hull of width
8r with a floor and two uprights. The floor thickness, wall thickness and
height above the floor are each r/2 rounded up. Barrels range from 7 × 8 to
14 × 16 cells. Their ends narrow by one or two cells on each side. The
preview, placement check and wood mask share the same silhouette. Fit
colliders to each mask and check its occupied pixels in player order before
stamping coverage.
A clipped or occupied placement consumes the action without adding matter. The solver
grows an array of piece pointers for placements and splits. Each piece owns
its original width × height material mask. Allocate all children before
rebuilding a body. Compaction preserves ID order. Local saves copy the live
pieces and rebind their shared images on restore.

Once per simulated second, the pre-solve compaction pass removes up to 16
pieces with one to three surviving pixels, in ascending piece ID order.
Removal clears any grips and counts the mask and any remaining barrel contents
as removed material. The pass rebuilds coverage from the surviving pieces.

**Anchored firs.** The placement coordinate is the bottom center. Firs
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

**Barrel contents.** The room seed, spawn tick and piece ID select water,
oil or blood. Count ten liquid units per occupied pixel at placement. The
reservoir contributes to material accounting without changing the wood
collider or buoyancy. Divide the remaining units by surviving area in
first-pixel order, carrying fractional remainders to the next fragment.
Removing the last pixel removes that fragment's remaining contents.
The digest and checkpoints include the material byte and 16-bit volume.

After the particle pass, use the low-priority cursor to visit up to 16
damaged, nonempty pieces per tick. Each missing pixel along a cut edge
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
cursor with a target speed capped at 32 m/s. Accounting for rotational
inertia lets off-center pulls turn the piece. Release keeps the momentum
and includes any final pointer motion. The grab and release are numbered
actions so a quick flick survives even between two display frames. The
intermediate drag target uses ordinary held samples and expires on silence.
Jump, flight, dig, cut and kick can interrupt a drag for one tick. If the anchor
survives, the host resumes dragging toward the last drag target while it
waits for the next sample. A cut elsewhere cannot redirect the grip.
Retries update movement without reapplying the action.
The digest and local solver save include active grips. [Prop tests](../tests/props.c)
exercise the same commands through host, peer, restore and replay.

After repairing prop masks, apply kicks in player-slot order from each
player's position at the start of the tick. Players face right on spawn and
keep their facing until the next horizontal input. A kick uses that tick's
horizontal input if present, or the stored facing otherwise. Scan up to seven
cells to that side from two rows below the feet to seven rows above, nearest
column first and bottom to top within each column. Rock and grid wood block
their row, and reach below the feet requires a clear path down the column.
The first prop or other player in the scan takes the hit. Props win ties
within one cell, then players in slot order. A prop on either layer receives
an upward and sideways impulse at its center. Size the impulse for the
default 6 × 6 box and cap the speed gain for small fragments. A sample derived
from the seed, tick, piece ID and player slot adds a small spin in either
direction, scaled down for larger props. Remove the struck pixel and rebuild
the mask immediately so later kicks see the cut.

A kick that misses players and props can launch up to three exposed grains
or drops of liquid at one cell per tick upward. Open surfaces also get one
cell per tick outward when the next column has room for the diagonal step.
Sand with air only on the player's side launches straight up from that face.
The viewer extends the player's boot for eight verified ticks after a kick,
including when the kick hits air.

**Impact damage.** A hard Box2D hit requires a new contact point, a closing
speed of at least 12 m/s along the normal and a positive normal impulse.
Ignoring persistent contacts prevents a held prop from wearing away under
steady pressure. Choose the greatest qualifying impulse per piece per tick
so a flat face loses one pixel even across several fixtures. Break ties in
solver order. Carve the nearest occupied local pixel, breaking distance ties
in row-major order.

Players have no solver bodies. Mark their cells before sweeping the foreground
masks. For each newly intersected player, check the striking pixel's incoming
speed and its average speed over the tick, including rotation. Either can
qualify at 12 m/s. A ledge can stop a fast beam just after it hits, and
another body can accelerate a prop during the solve. Ignore continued overlap
until the prop clears the player.

Resolve strikes after all players move. A hard landing also chips the first
foreground support under the player's feet from left to right. Remove each
struck pixel once, rebuild damaged masks, refresh the contact digest and
recheck support. Restoring a checkpoint reads contacts without applying
damage again.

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
tint the wood and preserve the waterline.
Water allows grabbing through it. Oil hides the prop and blocks grabs.
Grab mode skips grid wood, rooted pieces and props already held.
Placement previews hatch occupied cells inside the proposed mask, ignoring
drops drawn over air and leaving the hollow portion of a boat clear. Both
cues use the displayed tick. The host checks the actual placement or grab
again when sealing the input.

**Textures.** Noita's public [pixel scene guide](https://noita.wiki.gg/wiki/Modding%3A_Making_a_custom_environment)
describes separate material and visual files. Its
[physics image component](https://noita.wiki.gg/wiki/Documentation%3A_PhysicsImageShapeComponent)
also exposes an image and a material. Pixelfall stores the art as indexed
pixels in [texture.c](../src/texture.c). The house has a solid wood silhouette
and a separate color index per wall cell. Erasing a cell or burning its wood
clears the index, so rebuilding the wall cannot bring back a window.

Fresh props in one world share a pre-scaled image by texture, width and height.
One byte per pixel holds either a palette entry or a position in the repeating
16 × 8 wood grain. A background prop pixel with index zero in the view is
burning. Each spray click sends a numbered action. Apply the fixed stencil
in row order, skipping transparent pixels. Rock and wood take ink in the wall grid.
On visible props, the existing coverage map identifies the local pixel to
repaint. The first color change copies the image into the piece allocation.
Spray and Paint overwrite that same copy. Release the shared image when its
last user detaches or disappears. After fracture, each child with surviving
edits keeps a copy cropped to its occupied bounds. Clean fragments return to
the shared image. Use the flood fill's pixel list to size each child before
allocation, then copy just those pixels, leaving holes zeroed. On props, burning pixels
retain their color so quenching the flame reveals the original paint.

The Paint brush uses the same surfaces. A numbered press starts a fresh stroke.
Held samples and a numbered release after movement connect to the previous
brush position in the same slot. Leaving the room ends a stroke at the last
in-room point. Testing the squared distance to that segment gives a continuous
stroke with round ends, even for a quick flick. Bound each row
using the Manhattan length as an upper bound on the segment length. Trim both
ends with the exact squared distance test. Convexity guarantees that every
pixel between them is covered. A joining peer recovers the previous position
from the completed frame in the checkpoint. Local saves retain the same frame
so a host can resume a stroke and immediately publish a checkpoint.

Each delayed view composites walls and props into one color grid. Each slot
in the ring remembers which tiles need a fresh copy of the grid and wall art.
Accumulate material writes and cosmetic changes for all slots, even for
paint on sleeping tiles. A slot also remembers the tiles where it last drew
props or drops. Restore those tiles and clear their hit masks before drawing
the new overlay. This removes old silhouettes without touching earlier
verified views. Headless sessions publish only the verified frame for input
confirmation and checkpoints.

The checkpoint includes the grid and wall colors, plus each prop's texture
ID and any private pixels. Each process rebuilds shared images and reference counts
locally. The existing slot order decides overlapping edits. Simulation hashes
exclude the art, so replica tests also compare colors directly. Collision,
heat and buoyancy use the material grid and surviving wood masks.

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

The three delayed views save 720 KiB per session. The 320 live barrels used
655,360 palette bytes before sharing, excluding unused capacity. They now
share 120 bytes when fresh, own 38,400 after all receive ink, and retain zero
after removal. These figures exclude masks, metadata and allocator overhead.
Sampling the original barrel sprite on every draw took about 1.14 ms/tick
in a trial, which motivated sharing the pre-scaled image.

For the stamped barrels the raw checkpoint fell from 2,930,008 to 1,451,296
bytes, including savings from sizing the material masks and omitting empty
wall tiles. Zstandard already compressed most of the padding. Both transfers
were about 131 kB. The benchmark restores each scene in a second session and
compares cells, wall colors, overlay and live texture bytes. A separate
workload runs 80 cycles across all 16 sizes. Each cycle spawns five matching
barrels, sprays them and cuts them away. It checks that their image count
goes from one to five to zero.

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
16 cells per metre, downward acceleration of 24 m/s² and four substeps per
1/60 second. The grid uses the previous pose for picking. Circular erasure
also tests projected local centers so rotation cannot hide pixels between
samples. Edits clear each local pixel at most once.

Grid fire and embers ignite touching wood on every heat pass. A moving mask
also picks up fire as it sweeps through a hot cell. Between bodies, heat
crosses shared edges in world space. Within a body, each burning pixel
lights its four local neighbors every six ticks, even during rotation.
Spread precedes timer updates so fresh pixels cannot propagate immediately.
Water quenches exposed pixels before spread and again after displacement.
After this second quench, burning mask pixels that have aged at least twice
ignite adjacent grid wood and arm adjacent oil. Use the final pose so a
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

Sand bears weight wherever a continuous column reaches rock, grid wood or
the room floor. After the cell passes, propagate support upward across
tile seams using 64 columns per word. Each row combines fixed cells with
the intersection of sand and support below. Fit supported sand into the
same rectangles as terrain within reach of a prop. Bound reach by the
mask width plus height about the center of mass and one tick of maximum
travel, including a rounding margin. A fast tip and a broad impact obey
the same collision rule. Digging out the base wakes the supported prop.
Falling sheets and sand carried on moving masks stay mobile. Treating
every grain as terrain suspended props midair and pinned loaded boats.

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
same submerged cells. Keep the water or oil class of unobstructed liquid
in the existing visit byte across searches with fixed masks. Layer exchanges
update the class. Sand checks background coverage separately. Clear these
bits between displacement and particle motion. This saves collision queries
without changing queue order or the chosen outlets. During catch-up the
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
preserves handles and solver history. A late join uses the
[Box2D snapshot API](https://box2d.org/documentation/recording.html#snapshot)
to create a separate world on the joining client. Rebuilding from poses would
lose warm-start impulses, contacts and sleeping islands. A synchronized reset
would also change the simulation for existing players. Transferring the current
state keeps the result independent of when someone joins and avoids saving
the entire session. Recording version 3 identifies the beam scene and uses the
same frame records as version 2.

**Local results.** With rules revision 19 and `-O2 -g`, the same
`build/test-rigid` binary pinned with `taskset -c 6` and `taskset -c 14`
produced continuation trace `0x600871cae8388adc` on both cores. The 360-tick
beam test logged 771 collider builds and final digest `0xc6be40a083231789`.

The revision 19 headless `--beam-test` recording on CPU 4 matched playback
through tick 108,000. Playback started on CPU 12 and finished on CPU 6 of
the same machine. The rolling trace was `6a8b818b93365444` and the final
digest was `2e83d1839bbe9213`. All 14 ejected units landed. Both runs logged
three spill searches and 813 collider builds.

Before the surface splash changes, a headless recording on CPU 6 replayed on CPU 14
through tick 108,000 with trace `7fb6f350159e4c8e` and final digest
`01b6a95a4b889097`. A 30-minute ENet loopback run with the same executable
on CPUs 4 and 12 matched both values with zero gap repairs and zero missed
deadlines reported. Its 56,160,029-byte capture matched the headless recording
byte for byte. The script runs the interaction once, then lets the scene
settle. Physical two-machine qualification is still open.

#### Current wire contract

ENet connections scope slot identity and action
counters. The connection exchanges a protocol revision, rules fingerprint and
tick-zero digest. Interactive sessions use protocol 19. The read-only beam
script uses protocol 20. Beam hosts wait for the first ready peer. The
script owns both action sequences, so disconnecting a viewer leaves it running.

At tick zero JOIN confirms the digest of the locally built scene. For later
joins the host takes one checkpoint at a completed tick and sends it over
the reliable control channel with Zstandard compression. A four-byte action
acknowledgment precedes the compressed payload. The payload includes a
checksum, digest, players, grid, wall colors and the completed tick's length-prefixed
frame. Each grid has a 64-bit row mask per tile. Begin with a blank row
at each tile boundary. A set bit supplies 64 literal bytes and a clear bit
repeats the previous row. Validate the combined length from the masks
before expanding either grid.

The completed frame supplies avatars and cursor positions for the first view.
The peer starts stepping at the following tick. With physics active the
checkpoint also includes the transfer ledger, next IDs, grip anchors, last
solved terrain rows, dirty flags, airborne particles, piece masks, prop art
and the Box2D image. Pixelfall fields
use explicit little-endian encodings. Body references keep the solver index
and generation. On load we substitute the new solver's world slot, verify
terrain origins and check that each piece has its own body of the type
required by its surviving mask. The client rebuilds caches and coverage in
a separate world. It checks the digest and requested tick limit before
publishing the view and sending READY.

The Box2D image requires a trusted host and the same build. The checksum
detects corruption but cannot authenticate the sender. The uncompressed
checkpoint limit is 16 MiB. Oversized checkpoints fail the join without
stopping live play. Host work and transfer size depend on world complexity.
The existing 600-frame repair ring covers ticks elapsed during transfer.
The host creates no replay file unless recording is requested. The rolling
beam trace and transfer totals cover only the ticks simulated locally.

Each eight-byte player record contains 16-bit x and y, vertical speed biased
by 64 in one byte, 16-bit damage and one byte of flags. Bits 0 through 5 store
spawn, ground, heat, flight, swimming and left-facing state in that order.
The fixed seed is part of the initial digest.
A frame starts with a little-endian 64-bit tick and a one-byte slot mask.
Present slots carry two 16-bit coordinates, a tool byte, radius byte and
32-bit action number followed by one byte for movement, cursor visibility and prop layer.
A record adds a one-byte frame length and eight-byte
post-step digest. Recordings add tile hashes for diagnostics and an explicit
end marker. All participants consume the decoded frame, including the host.

Each live or repair batch carries the first tick and a one-byte count.
Each consecutive tick carries a slot mask, a mask of slots with updated
attributes, the inputs in slot order and the digest. Present slots always
supply coordinates. They supply the remaining seven bytes on their first
appearance in the packet and whenever those bytes change. Every packet
is independently decodable after loss or reordering. Reconstruct the
original records and validate the entire batch before updating history.
The file replay format is unchanged.

The host takes the last received held sample at cutoff and retains it for
two missed ticks. On the third it clears the slot, including the cursor.
Moving the pointer outside the room hides the cursor and releases the brush
while keeping keyboard input live.
A player repeats the oldest queued stamp until it appears in a verified frame.
The host accepts its number once per connection. Retries carry the latest
movement keys so steering continues during confirmation. Queue overflow stops the
session with a diagnostic. On normal exit the player waits up to 2.5 seconds
for outstanding stamps before reporting any unconfirmed edits.
Three-frame batches use sequenced
unreliable delivery. A gap requests up to twelve records on a separate reliable
channel. Conflicting copies fail the session. Playout estimates deadlines
from the newest tick's local arrival time.

A connected room peer requests a checkpoint on digest mismatch, a valid
batch beyond its 600-tick receive window or a gap the host can no longer
fill. The minimum ENet timeout is 20 seconds for room peers so a ten-second
history can expire while the connection survives. The application keeps
the last verified view and digest available while the peer waits. The
failed step has already mutated its working world. Only a verified restore
can resume stepping. File replay stops at the first mismatch.

The host clears the affected player's held sample and pauses broadcasts to
that peer during transfer. Each repair increments a per-connection generation
on both sides. The four-byte generation on input samples excludes delayed
controls from before the repair. The checkpoint acknowledges the last sealed
action for this slot, so the peer can retry any remaining queued actions in
order. Scripted beam controls stay with the host.

After READY the host sends its current tick as a catch-up target and resumes
broadcasts. The peer waits for TARGET before requesting gaps, even if the
host has already announced the final tick. Otherwise a gap request on the
repair channel could arrive before READY on the control channel.
The peer verifies each frame and enables input once it reaches the target
and trails the latest known host tick by at most two ticks.

A rejected replacement or another expired window triggers a fresh request.
The client stops after three failed requests. Verifying 600 consecutive
ticks renews that budget. Initial join failures and oversized snapshots
still fail the connection explicitly.

The host keeps 600 ticks of subsystem and tile hashes (about 4.2 MiB). A
diverging peer logs its sealed frame and both digests, then sends its hashes
with the request. The host compares the same tick and reports differing
subsystems and the first differing tile if still retained. The rigid body
hash includes the transfer ledger.

The [recovery test](../tests/net/recovery.c) changes a beam mask at tick 80 and
a grid cell at tick 110. It also stalls one simulation for 601 ticks, rejects
a checkpoint with an incorrect digest and verifies the retry. A second peer
checks every tick throughout the exercise. Separate cases cover a request
that outlives the host's history and three consecutive rejected checkpoints.

`make test-network` starts four clients at staggered times. The host omits
one isolated send and six consecutive sends per second. The run ends at tick
149 during a burst, so clients must use the final tick announcement to detect
the last gap. All four loopback clients recovered missing frames, reported
estimated deadline misses and agreed with the host and file replay. A separate client compiled
with the sand and water brushes exchanged was refused before play. These are
local protocol checks. The physical Wi-Fi run in the plan remains open.

The [simulated Wi-Fi test](../README.md#simulate-wi-fi) routes each client's
UDP traffic through a separate loopback socket. Applying faults below ENet
exercises its sequencing and retransmission as well as the game's gap repair.
Each direction has a fixed random stream indexed by datagram arrival order.
The disrupted link also drops traffic from 2.9 to 3.15 seconds after its first
datagram, spanning the second scripted cut. The run requires observed loss
and reordering, repair after missed deadlines, two confirmed cuts per player
and the same tick-240 digest on host, clients and replay. Reading the recorded
frames checks that each cut appeared exactly once. These checks cover recovery
on a shared machine. Radio contention and presentation latency still need the
physical tests in the [plan](pixelfall-plan.md).

### Streaming a local view

Run [`--stream` on both endpoints](../README.md#stream-a-local-view) to try
protocol 22 in an interactive room. The host still advances and records every
sealed tick. The client allocates a `StreamView` and a bounded decode buffer.
It never builds the initial room, loads a full checkpoint, runs Box2D or
compares a local view to the global digest. Screen-space culling of commands
would break the simulation. A pressure pass can follow a connected pool out
of view and back in one tick. A cut can affect a distant part of a rigid body.

**Interest and lifetime.** The host uses each slot's confirmed player position
to center a 640 × 384 view. It adds two live tiles per side for camera easing,
shading and tool previews, then one prefetched ring. Rounding out and clipping
gives at most 15 × 11 live tiles and 17 × 13 total. The outer ring freezes at
its last transmitted contents even if the host changes those tiles. On entry
to the live area, send the difference from those cached contents. On eviction,
forget the baseline. A newly covered coordinate always starts from zero,
including when its ring slot used to hold a different tile. Camera lag is
limited to 40 cells from confirmed center, leaving room for an 80-cell fir.
These subscriptions never affect host simulation activity.

**Transport.** The connection checks the protocol and rules fingerprint.
The final eight hello bytes carry an optional stop tick. If that tick has
passed, the host refuses the join before sending terrain. On the reliable
ordered control channel, send a compressed local baseline, then differences
from the last queued view. Updates carry base and target ticks, cumulative
action and input sample acknowledgments, and nearby avatars, cursors and
grips. A remote stroke can be visible while its owner is far away. Filter the
two positions independently. For each live or newly cached tile in row order
send a change mask, then XOR bytes for changed planes only. The planes are
composited material, palette index, pickable, airborne, foreground and
background. On changed material planes, first predict aging fire and rising
smoke from the old tile and tick gap. Both endpoints use the same guess,
even for a stale tile. The XOR difference corrects every miss. Unchanged
tiles never advance on their own. Skip prediction for gaps longer than a
smoke particle's lifetime. Compress with Zstandard level 8 and use ENet's
packet checksum. Publish all layers together after checking the base, tick
range, lengths and acknowledgments against the samples and actions sent.
A broken stream terminates the connection. Rejoin for a fresh local baseline.

Normally send every second tick, sooner on a newly accepted action. After
three outstanding views, wait for an application acknowledgment and combine
further changes into the next update. The final tick or requested stop tick
can force one more send. Reliable delivery can still delay later views
behind a lost fragment. The queue limit bounds outstanding views, not delay
or bandwidth. Other peers have independent baselines and queues.

**Feedback.** The client samples at 60 Hz and uses the shared player
controller against confirmed cells and foreground masks. Rebuild the
displayed pose by replaying up to eight unacknowledged samples, applying
each jump, kick or flight toggle once. Keep one second of input history
so a brief stall holds the predicted pose at the eight-sample limit. Once
the history runs out, fall back to the confirmed pose. Tint pending edits
separately. Damage, terrain, fragments and the
next collision field always come from the host. A skipped or delayed input
can cause a visible correction.

**Measured application downlink.** Run `make bench-stream`. One 360-tick
simulation has two players breaking the beam and one hovering over the dunes.
Compare actual compressed view messages per remote player with the usual
three-frame command batches on the same ticks. The interval sweep also
sends early on a newly accepted action and forces the last tick. The table
excludes initial views, ENet headers, acknowledgments, retransmissions and
uplink. Measurements used GCC 16.2.0, `-O2 -g`, Zstandard 1.5.7 and an
i7-12800H. Rates are decimal kbit/s.

| Protocol | Beam peer | Dunes peer |
|---|---:|---:|
| Commands at 60 Hz | 46.7 | 46.7 |
| Stream at 60 Hz | 362.6 | 20.8 |
| Stream at 30 Hz (playable) | 208.5 | 10.4 |
| Stream at 15 Hz | 134.3 | 5.2 |

The initial views were 3,068 and 3,608 bytes. The largest live 30 Hz beam
update was 2,361 bytes. On the same beam trace at 30 Hz, plain XOR with
level 1 used 291.1 kbit/s. Predicting fire and smoke reduced it to 238.2
kbit/s. Level 8 reduced it further to 208.5 kbit/s at the cost of extra
encoding work. On this build the client cache and decode buffer
each use about 2.16 MiB, excluding ENet, compression and rendering. The host
also holds a cache per peer. This trace favors commands for busy overlapping
views. Try [isolated regional replay](#escape-route-b--regional-replication)
where dependencies permit it.

**Local checks.** With a headless demo host and four streaming demo clients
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
Wi-Fi traffic before changing the default.

The host still uses the resident finite map and 16-bit input coordinates.
For on-demand generation, first separate signed global tile keys from local
cell offsets and version the coordinate encodings. Keep the seed, generator
version and revisions of edited pages on the host. Load saved changes before
publishing a generated tile. Never treat an unavailable page as air. A
client needs only the resulting subscribed tiles.

### How to falsify the recommendation

Use recordings from the same busy room for the next comparison. Keep a counterfactual encoder alongside the command stream in the test harness. Feed it a detached copy of the visible material and collision fields, use the true acknowledged baseline at that peer’s RTT, and account for fragmented packets and resends. If this stays inside the measured link budget at p99 while the replicated CPU step misses on a target laptop, a host stream becomes an attractive primary design for that hardware. Keep the benchmark even after choosing a model.

## 4. Engine boundaries

Keep one reusable simulation library. A replay file, a test harness and the live session all supply the same input to it. The listen server runs the simulation once and retains verified output for its own delayed view. It does not need a second local copy.

```mermaid
flowchart TD
    A["Player inputs and one-shot actions"] --> H["Host selects frame t"]
    L["Host Lua decisions from t−1"] --> H
    H --> S["Host CPU step"]
    S --> F["Sealed frame and digest"]
    F --> R["Client CPU step in tick order"]
    R --> V{"Digest matches?"}
    V -->|Yes| P["Present verified tick"]
    V -->|No| C["Hold last view and restore checkpoint"]
    C --> R
    S --> P
    S --> L
```

| Component | Owns | Boundary to enforce |
|---|---|---|
| `pf_sim` in C17 | World pages, tiles, cells, deterministic queues, players, body masks and particles | Only a fixed tick and an ordered frame change the world. No sockets, real time, GPU or script callbacks in the cell loop. |
| `pf_rigid` | Box2D adapter, collider cache, shape generation, stable body IDs | Build and mutate solver objects in stable order. Keep the solver behind a small interface so recorded body effects can replace it. |
| `pf_session` | Authority, tick clock, input policy, history, checksums and checkpoint lifecycle | The same frame bytes feed replay, network and desync traces. |
| `pf_net` | Datagram transport, pacing, repair requests and bulk transfers | Explicit byte encoding and bounded queues. The network thread never mutates a tile. |
| `pf_view` | Local camera, textures, sound, cursor, optional presentation prediction | Reads immutable snapshots. Cosmetic randomness never affects simulation. |
| Later, `pf_game` | Gameplay objects in [Flecs](https://github.com/SanderMertens/flecs), scripted decisions in [Lua](https://www.lua.org/manual/5.4/) | Give actors stable game IDs. Collect and sort system outputs. Only the host runs state-changing scripts. |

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

**Scripting.** After the networked prototype, let host Lua read a snapshot of tick t and emit bounded, typed commands for t+1 or later. Every simulation, including the host, consumes those commands exactly once. Restrict direct world writes. A script choosing to ignite oil emits one command. The C rules determine which adjacent cells catch fire. Store future scheduled simulation commands in shared state. Private script state belongs in a host save, outside the replica digest. UI scripts may run locally.

## 5. Pixels, rigid bodies and tick order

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

**Default playable world.** The 3,200 × 1,152 grid spans 50 × 18 tiles in one
solver. All 900 tiles remain resident on every peer. Per-tile work sets
use fifteen 64-bit words in row-major order. Player
positions still fit in 16-bit subcell fields.

Before each tick, build a 640 × 384 simulation area from each participating
player's committed position. Add 128 cells on all four sides, round outward
to 64 × 64 tiles and combine the rectangles with physical tool targets.
Overlapping tiles advance once. Delayed cosmetic strokes can recolor paused
surfaces without advancing timers or waking the solver.

Each tile stays active for 120 ticks after the last player leaves. The digest
and checkpoint include one countdown byte per tile in row-major order.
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

Each window eases its 640 × 384 view toward the local player in the
displayed verified snapshot. The backdrop extends past the map edges.
Resolve input against the last presented view before queuing a stamp.
A stationary held brush follows the scrolling terrain. The frame contains
world coordinates, so retries, late joins and replays need no camera state.
The [travel test](../tests/travel.c) walks the entire route in both directions
while a second player stays at spawn. Replay follows the first participating slot
so a headless host can record a distant guest's journey.

**Simulation activity and camera visibility are separate.** Each replica derives activity from the same committed player positions and scheduled effects. Camera shake, monitor resolution, zoom, packet arrival and how fast the local disk loads are irrelevant to physics.

1. Give each player a fixed simulation footprint with a guard band. Start with a tile-aligned 10 × 6 tile core and two tiles on each side. If a freely moving view straddles one more tile, reserve it or reduce the guaranteed visible area. The guard must cover the remaining camera offset, motion before the next activation and the longest permitted interaction. Add explicit swept paths for exceptional fast effects.
2. Union all footprints, pending transfers, material fronts still allowed to run and reachable body bounds. Deduplicate by global tile coordinate. Assign no player ownership. A body that spans three tiles is still one object stepped once. Splitting and rejoining player groups simply changes this union.
3. Use a resident 512 × 512 page as an optional storage unit containing 8 × 8 simulation tiles. Generate pristine pages from a versioned coordinate seed. Store changed pages in a keyed backing store with a revision and digest. Begin with a finite resident map. For huge coordinates, evaluate [Box2D large-world support](https://box2d.org/documentation/large-worlds.html) before adding multiple solver worlds.
4. Wake the destination **before** a transfer across an active edge. For an unloaded page, stage its data and schedule an activation frame once ready. Hold the crossing consistently until activation. Never treat one machine’s missing data as empty cells. Large teleports use a ready barrier. Regular motion should prefetch well in advance.
5. Keep abandoned hot tiles awake for a fixed grace period, e.g. 120 ticks. Sleep settled material immediately when safe. Beyond the grace period, freeze complete interactions together at a deterministic boundary, including pending particles and body dependencies. Close the frozen frontier to transfers until woken. Persist timers as remaining duration. A spreading fire can pause far away. Make this visible in the debug overlay. If uninterrupted off-screen propagation is required, benchmark an explicit additional frontier budget.
6. Use the same deterministic priority and tie-break for optional distant work on every peer. Never throttle a particular replica’s nearby fire to save its frame rate. If the mandatory union cannot fit, fail the capacity test and change the architecture or a globally negotiated setting.

**Capacity arithmetic.** One 14 × 10 tile footprint is 573,440 cells. Five disjoint footprints are 700 tiles or 2,867,200 cells. A four-byte array costs 10.94 MiB, an eight-byte array 21.88 MiB. A full sweep at 60 Hz is 172 million cell visits/s. This excludes padding for resident pages, extra activity, sparse records, solver data and history. A 512² page at four bytes per cell is 1 MiB. Even two identical active arrays can understate total memory substantially. Count active cells, touched cells, loaded bytes and checkpoint bytes separately.

### Five-player trace

[Run the traces](../README.md#split-and-reunite-five-players) with the same
frame codec, 60 Hz host, ENet history, two-tick playout and verification as
the beam test. The host supplies all five slots. Each process steps the
union, including rooms outside its camera. A route starts only after all
four peers have acknowledged tick zero. The initial digest distinguishes
routes. File recordings and live joins still use the single-room format.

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
body state together. Walkers move on a flat strip until wholly inside the
room and change owners after that tick's solve. A drain wakes and loads its
destination before removing liquid. A reserved drop lands after the basin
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
the same row encoding as a late join. Keep the seed and digest alongside
the checkpoint so the global hash can include a frozen page directly.
Local saves can exceed the 16 MiB transport limit. Loading blocks that
replica at the scheduled tick until it
verifies the restored digest. Allocation or verification failure stops
the session. The global hash folds page keys, grace deadlines and page
digests in row order, including frozen pages. It also covers player
locations, including walkers on the approaches. Disk timing, residency
and the camera are excluded.

**Evidence.** The [CPU test](../tests/regions.c) checks every tick against
a fully scanned, resident copy. The players start together, split 2 + 3 at
tick 85, occupy 700 distinct tiles at tick 169 and leave an ignited room
after tick 420. It freezes at 541, wakes remotely at 651 and receives its
player again at 701. At 785 the two guards meet at x = 0. A beam spans
the boundary, water crosses a tile corner and both groups walk to one
140-tile footprint. The test checks the original edits, fire lifetimes,
body masks, wall colors, spill conservation, player ownership and camera
independence. At tick 1,092 of the headless travel trace, the eight frozen
page buffers occupied 3.15 MB with row encoding and 61.88 MB with full
grids. These are the sums of the allocations' usable sizes, excluding active
worlds and scratch space.

The following headless run predates the wider default world. Its station
arrays held 10 × 6 tiles. The current trace keeps those logical bounds
inside the larger world arrays. The run used the i7-12800H's eight efficiency cores
(`taskset -c 12-19 make bench-regions test-regions`), GCC 16.2.0,
`-O2 -g`, serial Box2D 3.2.0 and seed 57017. Times are milliseconds for
one tick, including frame application, simulation, hashing, local view
extraction and host broadcast when applicable. The network rows report
the process with the highest p99 of five on loopback. Rendering, socket
polling between ticks and packet transit are separate.

| Workload | Ticks | p50 | p95 | p99 | Maximum |
|---|---:|---:|---:|---:|---:|
| Shared, one process | 840 | 0.756 | 1.207 | 1.258 | 2.225 |
| Split, one process | 840 | 3.655 | 5.226 | 5.475 | 8.898 |
| Split, five processes | 840 | 4.729 | 6.020 | 6.373 | 9.398 |
| Travel, five processes with one delayed load | 1,092 | 4.583 | 6.931 | 7.573 | 108.137 |

All replicas agreed through split digest `11a04510509d257c` and travel
digest `d572a738b84bcce4`. Travel transferred 8,095 units through drains,
ejected and landed 20 drops, stored 14 pages and loaded six. The host
spent 1,092,578 µs across 1,010 unattended room steps, including the fires
and their interacting contents. The 100 ms injected load shows up in
the delayed peer's maximum. The local p99 stayed under 12 ms with one
worker, so the parallel scheduling experiment remains conditional. These
measurements cover one machine. Repeat on the intended hardware for LAN
qualification.


## 7. Wire protocol, playout and recovery

### Authority and input

Use a star with a listen server and up to four remote peers. Direct IP and port are sufficient. Start with [ENet](https://github.com/lsalzman/enet) and its [independently sequenced channels](https://github.com/lsalzman/enet/blob/master/docs/design.dox). No encryption, matchmaking, accounts, host migration or relay are in scope. On host departure, end the session cleanly. Check packet sizes, tick ranges, IDs, counts and decompressed lengths even on a trusted network.

- Negotiate protocol revision, simulation build fingerprint, material and script hashes, world generation version, tick rate, solver build and precision, seed and session epoch. Reject incompatible peers before allocating world state. Assign each player a stable slot plus generation.
- For tick t the host accepts inputs until a fixed deadline. It runs its own player through the same policy. Use the freshest eligible continuous sample for each slot, keep the previous held state for at most two missed ticks, then neutralize. Never synthesize a new jump, cut or cast from a repeated held state.
- One-shot actions carry a monotonically increasing ID per slot generation. Retain until explicitly accepted or rejected. Deduplicate both original and retransmitted copies, and move a late valid first arrival to the next open tick if within the agreed age limit. Reject stale actions explicitly. Resolve simultaneous actions in slot, then action-ID order. Host decisions never rewrite a sealed past.
- A host frame contains all effective inputs, accepted actions, host-only commands and ordered lifecycle changes. Deterministic simulation results such as fire spread do not also arrive as commands. For a chain reaction, choose a single owner of the decision. Log frame t even if empty.

### Logical messages

Use little-endian fixed-width fields with explicit lengths, a session epoch and monotonic sequence numbers. Keep simulation ticks 64-bit, use slot generations for reconnects and reject stale epochs. The table specifies semantics for the engine, separate from the compact probe format.

| Channel | Typical payload | Delivery |
|---|---|---|
| 0 · control | Hello, readiness, roster assignment, clock samples, pause or resume negotiation | Reliable ordered for lifecycle. Time-sensitive probes may use a dedicated unreliable path. Physics changes still require a tick frame. |
| 1 · input | Target tick, sample sequence, quantized axes and aim, held bits, unacknowledged action IDs, highest contiguous verified tick | Unreliable sequenced at 60 Hz with recent samples repeated. Retry outstanding one-shots until resolved. |
| 2 · frames | Latest sealed frames, tick, selected input sequences, effective actions, extra commands and post-step digest | Unreliable sequenced with rolling redundancy. Begin with current plus previous two complete frames. Process embedded ticks in ascending order. |
| 3 · repairs | Missing range request, exact immutable frames, larger command blocks and their content IDs | Reliable delivery independent of checkpoints. Reject conflicting copies. |
| 4 · bulk | Checkpoint manifest, compressed blocks, changed page revisions, integrity data | Reliable, split into bounded blocks and paced below live traffic. Include an epoch and checkpoint ID on every block. |

Independent channels still compete for link capacity. Give fresh frames and input a reserved send budget. Aim for datagrams around or below 1,200 bytes **including transport framing**, measure actual packets and avoid IP fragmentation. Serialize a whole new frame first, then only as much redundancy as fits. Put oversize content on the repair path by ID, reserve an activation tick and stage in advance where possible. A client missing any constituent waits for completion. Enforce per-tick script budgets and deterministic overflow queues. Avoid relying on a large all-or-nothing unreliable payload. See [packet fragmentation and reassembly](https://gafferongames.com/post/packet_fragmentation_and_reassembly/).

As an engineering allowance, a 24-byte envelope and three 128-byte frames cost 408 bytes per peer per tick. Four copies at 60 Hz cost about 0.78 Mbit/s application downlink. A 64-byte uplink per peer per tick adds 0.12 Mbit/s. Record repairs, headers and checkpoints separately. The measured radio path, especially with a wireless host, matters more than nominal router speed.

### Timing and perceived latency

Call the host cutoff for simulation tick t **H(t)**. Its period is 16.67 ms. Estimate the host clock with repeated ping/echo timestamps and smooth the offset using low-RTT samples. Never vary the physics timestep to track the clock. Initial settings are one tick of input lead and two ticks of presentation delay.

| Time relative to H(t) | Work |
|---|---|
| About −16.7 ms | Sample and send input for t. Update the local cursor and aim immediately. |
| 0 | Close t, decide missing input, advance the host. |
| Example +8 ms | Host finishes, hashes, stores and transmits the sealed result. |
| Example +13 ms | A receiving peer has the frame after 5 ms of one-way transit. It simulates and verifies immediately. |
| Example +21 ms | Client has finished an 8 ms step, leaving about 12 ms of slack. |
| +33.3 ms | All displays, host included, target t. Present only if verified. |

This schedule costs roughly **50–67 ms from input to the scheduled view**, depending on sample phase, plus display latency and any misses. The numbers above illustrate one tick. At 12 ms per machine and 10 ms transit the same schedule already misses. Measure the joint distribution `host step + send queue + delivery + client step`. If it is too tight, send the finalized input vector at cutoff while the host simulates, then a small verification digest on completion. Clients may compute in parallel, but still wait for the digest before publish.

For missing t, buffer future frames, request the gap as soon as it becomes evident, and retry before the history expires. Do not block the host on that client. Hold its last verified view for a short gap. Catch up by stepping every frame in order with a bounded work allowance and omitting intermediate draws. For a longer gap show an explicit resync state and neutralize the affected player. Never let an unverified client commit interactions. Consider a coordinated pause on sustained overload during private co-op.

If needed, use [player-only prediction and reconciliation](https://www.gabrielgambetta.com/client-side-prediction-server-reconciliation.html) for the local avatar against the last confirmed collision field. Keep the prediction in a presentation copy. Predicting a hole, a fragment, an item pickup or a flame that can damage someone would undermine the consistency goal. [Interpolate](https://gafferongames.com/post/snapshot_interpolation/) remote actors only between compatible verified states. A topology change is a hard boundary. At fracture, display the matching masks and terrain atomically.

### A concrete collision between inputs

At tick 419 the beam straddles x = 63 and 64, a tile seam. Player two cuts the only pixel connecting its two halves at x = 63. Player four ignites the same pixel. The host accepts both attempts in slot order for tick 420. The cut removes the connection. Ignition sees air and has no effect. The fracture pass creates two pieces once. The solver steps them, displaced water enters the droplet queue and everyone hashes the resulting state.

One peer misses the tick 420 packet. The packet for 421 contains both frames. It first executes 420 locally, checks its digest, then executes 421. A repeated cut with the same action ID causes no second edit. If 420 is still unavailable at its deadline, that peer briefly holds 419. A peer that substitutes a guessed ignition could create a permanent, spreading discrepancy. Include this sequence as a regression fixture.

### Verification and repair

**Hash what affects the future.** Start with a full canonical serialization in tests. For production, update digests for changed tiles and fold them into a stable tree keyed by world coordinate. Include cold page revision roots, player state, sorted bodies and masks, solver continuation state, particles, queue order, pending commands, dirty work that affects outcomes, counters, allocator IDs and RNG state. Exclude pointers, padding, cosmetic data, local clocks, network acknowledgments and render caches. Compare matching tick numbers. Periodically recompute from scratch to catch missed invalidations. A fast 128-bit digest is sufficient for diagnostics. Maintain subsystem and per-tile digests to locate the first difference.

**Fast repair** uses the exact missing frames from a bounded host history, initially 600 ticks. A newer frame never substitutes for a gap. When a duplicate has the same tick and different bytes, preserve both versions and fail the session test.

**For divergence, late join or expired history**, use a consistent checkpoint
and subsequent frames, as in [Factorio’s background catch-up](https://factorio.com/blog/post/fff-149).
The [room protocol](#current-wire-contract) stages the resident world in one
bounded transfer. A single-tile patch can miss consequences that have already
spread to neighboring cells and bodies. Measure bulk traffic and live frame
lateness together before deciding whether to split and pace the transfer.

## 8. Failure modes and alternatives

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

The [stream experiment](#streaming-a-local-view) tests host-simulated, view-specific state streaming. Further options follow. Send material, collision-relevant flags, visual heat and compatible entity/mask versions for one presentation tick. Encode changed subtiles with a bitmap, runs, XOR or full replacement, selected by measured size. Delta against a **per-peer acknowledged baseline** with a base revision and target revision. Replace stale baselines, repeat final changes until acknowledged, and stage related body/terrain changes as one transaction. Prioritize hazards and contact zones, then age other updates to avoid starvation. See [snapshot compression](https://gafferongames.com/post/snapshot_compression/) and [state synchronization](https://gafferongames.com/post/state_synchronization/). Re-run the busy-scene bandwidth and latency gates before adopting it.

**Recommendation.** Keep the shared command path as the LAN default and replay reference. Compare streaming on the slowest intended machine when client memory, CPU or world size makes a full replica impractical.

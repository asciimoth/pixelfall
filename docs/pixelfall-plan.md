# pixelfall · Implementation plan

**First goal** — Two computers on Wi-Fi can cut the same support, release water onto fire and agree on the falling pieces. **Capacity goal** — One host and four remote players can repeat the experiment together, in five distant regions, and after reuniting.

Pixelfall is a work-in-progress C17 game engine. A player-hosted server decides one ordered command frame per fixed 60 Hz tick and simulates the active regions. Clients receive nearby views over ENet and predict local movement. Replay verifies the recorded frames. See **pixelfall-architecture.md** for the research, protocol and alternatives. **pixelfall-probe.c** is a standalone replication cost experiment. See the [run instructions](../README.md) and [room measurements](pixelfall-architecture.md#shared-room-experiment). Physical LAN qualification remains open.

## Build order

| Stop | Demonstration | Decision unlocked |
|---|---|---|
| A · First network session | Two windows on different machines edit one falling-sand room. | Do both players see the same edits and receive confirmations? |
| B · Full interaction | A burning, cuttable body falls into water and splits identically. | Can the solver and grid share a deterministic tick? |
| C · Five players | The group splits, stays busy and returns. | Does the weakest target machine have enough CPU? |
| D · Recovery | A stalled or joining viewer catches up. | Can the host serve it without delaying other viewers? |
| E · LAN qualification | Five physical machines pass the timing and visual checks. | Is it time to add content and production rendering? |

Measure early. A real two-computer test happens at A. Make each stop independently runnable before adding another subsystem. Run short five-process tests as soon as A works.

The next milestone check is A2 on two physical Wi-Fi machines. The [B1 gate trace](pixelfall-architecture.md#gate-trace) now checks host, peer and replay. The [B2 beam trace](pixelfall-architecture.md#beam-trace) runs locally. Physical two-machine checks remain manual.

## A · First network session

### A1 · One executable and a reproducible room

- [x] Create a small C17 build with a headless path and a temporary palette-texture viewer. Use one binary with host, join and replay modes. Keep each world in its own allocation so tests can run multiple instances.
- [x] Split files by current need. Begin with `sim.c`, `frame.c`, `session.c`, `net_enet.c`, `view.c` and `tests/replay.c`. Add a solver adapter and a checkpoint codec when their first tests exist.
- [x] Hard-code a 640 × 384 room, two visible player cursors, a platform, sand and water. Add place and erase tools. Use 64 × 64 tiles in a fixed array, integer updates, per-pass visited marks and a continuous world-row traversal with one worker.
- [x] Define the frame encoder and decoder first. Write canonical byte fixtures for a no-op, simultaneous edits to the same pixel and an edit crossing four tiles. When recording, the host steps the decoded frame just as replay does.
- [x] Save the seed, initial state fingerprint, frames and post-step digests. Replay 10,000 ticks twice at different display rates. Compare every tick. On mismatch, print the first tile and field.

### A2 · One host, one peer, immediately

- [x] Connect by IP and port with ENet. Check the protocol, rules fingerprint and script, assign a slot and send a compressed local view.
- [x] Send held controls plus numbered discrete actions. Deduplicate retries. Stream changes from the previous queued view and hold the last confirmed state during a gap.
- [x] Show immediate cursor feedback and bounded player prediction. Report view tick, RTT, unconfirmed samples and incoming bytes on the client. Report simulation costs, digest and outgoing bytes on the host.
- [x] Run a host and four clients with [injected UDP delays and loss](../README.md#simulate-wi-fi). Check recovery, exactly-once cuts and headless replay.
- [ ] Run two physical machines on the access point. Both players dig, fill and erase while a pool crosses tile edges. Play back the captured log headlessly.

**Pass A** — Ten minutes at 60 Hz gives 36,000 host ticks. Every recorded tick matches replay. Each received view matches the host at its tick. Dropping packets cannot duplicate an edit. Delaying one viewer leaves other players running.

## B · Prove the hard interactions

### B1 · Burning material and a cuttable support

- [x] Add wood, timed fire and smoke, water extinguishing and a circular destructive edit. Use an explicit reaction pass, keep active timers updating and apply simultaneous edits in player-slot order.
- [x] Give players dynamic bodies with fixed rotation, force-based movement and kick impulses. Track grounded state, subcell position, contact damage and one interaction action. Confirm that a removed floor affects every player on the same tick.
- [x] Add a wooden gate to the room above the hearth and below the water tank. Test both players cutting opposite ends on the same tick, with the remaining wood staying fixed as water drains onto the hearth.
- [x] Record water movement, the first exposed cell and player support in the gate scenario.
- [x] Add oil and defer secondary detonations into a stable queue.

### B2 · Put the solver behind the replay test

- [x] Pin one Box2D C build and floating-point configuration. Make a falling rectangular beam with a local mask and two supports. Fit simple rectangle colliders first. Split with a four-connected flood fill and regenerate fixtures in stable order.
- [x] Add swept collision checks, occupancy and displaced-water particles. A beam entering a full tank must eject water. Landing a particle must clear its previous owner. Count additions, conversions, removals and spills at every tick.
- [x] Implement solid-only collider invalidation, wake on removal, sleeping and neighbor-seam tests. Log collider builds and time separately from the solver step. Add an asymmetric rotating fragment to expose rounding errors.
- [x] Save and restore the solver locally in a test now, including a stack at rest and a breaking beam. Replay the next 5,000 ticks. Test two CPUs with the same binary. Check the solver’s continuation, ordered contacts, masks, impulses, particles and active queues.

**Pass B** — The stream reproduces the host's visible fracture, water release and damage at matching ticks. Replay preserves every fragment ID and mask. A saved tick continues identically.

- [ ] Run the [30-minute agreement test](../README.md#break-a-burning-beam) on two physical machines. Local runs use two cores of one host.

## C · Five players and a moving active area

The [five-player trace](pixelfall-architecture.md#five-player-trace) passes locally. Run `make bench-regions` for the fixed baseline and `make test-regions` for split, freeze and reunion. Five-machine qualification remains at E.

The [default playable world](pixelfall-architecture.md#6-five-cameras-in-one-world) uses the same two-tile guard and 120-tick grace period in a signed world with on-demand tile generation. The scripted `--regions` trace also exercises eviction and reload.

- [x] Before streaming, create five fixed rooms separated by empty coordinate ranges. Run one tool and one moving body in each. Measure one process doing the union versus a shared room. Then run a host plus four independent peers. Record the worst machine’s p50, p95, p99 and maximum tick costs.
- [x] Replace the array with sparse, signed tile coordinates. Keep a fixed player-centered activity radius, two-tile starting guard, bounded off-screen grace period and explicit transfer wakeups. Global tile IDs survive travel. Render only the local camera.
- [x] Add deterministic dirty rectangles and tile sleep. Check against an always-scanned reference on the same scenes. A newly opened outlet must wake the water above it. Track the difference between changed cells, tested cells and tiles whose colliders changed.
- **Conditional, deferred.** Parallelize only if the timing budget needs it. Preserve dependencies across connected rows, bound all reads and writes, use private job outputs, sort merges and test shuffled schedules. Compare one worker against 2, 4 and 8 on the same logs.
- [x] Put players in one group, then two groups of two and three, then five independent regions. Cross x = −1 and tile corners. Walk toward each other while water crosses an edge and a beam spans two active rectangles. Leave an ignited room and revisit after the freeze threshold. Test a remote activation and a teleport.
- [x] Add cold page persistence only after the resident test passes. Start with a memory-backed page store. Restore sleeping timers, edited terrain and bodies. Delay the host’s first cold load artificially. Verify that wall time and camera position never decide when cells become active.

**Pass C** — No duplicated body, missing spill, reset terrain or double-stepped overlap. A camera-only change leaves the digest unchanged. The host sustains the mandatory union. Log the cost of keeping abandoned fires active separately.

## D · Stream recovery and join

Run `make test-network` for the [ENet recovery test](../tests/net/recovery.c)
and impaired links. See the [wire contract](pixelfall-architecture.md#current-wire-contract).
Local checkpoint validation and replay remain part of `make test-unit`.

- [x] Join during a burn. Validate complete views before publication and reject wrong baselines, truncated updates and invalid acknowledgments.
- [x] Bound each viewer's backlog to three ordinary updates. Coalesce unsent changes and force the final view before shutdown.
- [x] Stall a viewer for over ten seconds, then resume. Verify that another viewer receives the fracture and splash while the first is stalled.
- [x] [Define assets and props in Lua](../LUA.md#assets-and-props). Exercise reusable handles, placement and texture bindings, worker-side generation, scripted placement, sleeping pieces and replay.
- [x] Run the default demo through [Lua props](../demos/default/props.lua), [placement variants](../demos/default/tools.lua) and [worker modules](../demos/default/map/terrain.lua). Verify shared image remapping, script state and pending events on checkpoint restore. Exercise [view-local image reuse](../tests/skin.c) with sleeping tiles and delayed packets.
- [x] [Stream texture images](pixelfall-architecture.md#texture-delivery) independently of views. Check proactive pushes, pulls by numeric ID and late arrival while the client continues drawing and receiving edits.
- [x] Extend the [Lua runtime](lua-runtime-plan.md) with lobby events, player input, loaded-world queries, forces and timers. Verify replay, cold reads and local-only client controls. Compare timer workloads with `make bench-timers`.
- [x] Add [Lua messaging](lua-messaging-plan.md) across the network and map worker. Verify ordered replies, coalesced public state, late joins and deterministic replay.
- [x] Move [local controls and UI](lua-ui-plan.md) into Lua. Exercise the demo HUD, minimap placement, previews, input and replay. Test a separate game with no tools, a custom Escape binding and team visibility.
- [x] Reconnect with a fresh cache and action sequence. Reject incompatible scripts and joins past the requested stop tick.

**Pass D** — A stalled viewer receives the correct final view. Other viewers keep advancing. Each numbered cut takes effect once. Measure the impact on other players during LAN qualification at E.

## E · Qualification on the intended Wi-Fi

These are **proposed thresholds**. Measure the real network first. A laptop running five processes is useful for correctness and can distort CPU, scheduling and radio results. Record each physical machine, OS, build fingerprint, access point, band, host connection, signal conditions, traffic and test seed. Try both a wireless host and a wired host with wireless peers.

| Scene or fault | Run | What must be observed |
|---|---|---|
| One shared room | 5 players, 30 minutes, repeated cuts, tank release and sustained fire | Same visible material and body masks at a common tick, no mismatched interactions. |
| Five independent rooms | 5 players, 30 minutes, recurring liquid flow and collapses | The worst machine meets the timing budget. No hidden per-peer throttling. |
| Split and reunite | At least 100 transitions, including overlaps and a cold return | No duplicate matter or fixture, missed wakeup, stale revision or ownership seam. |
| Ordinary network model | Repeat traces at 5, 10 and 20 ms RTT, 0–5 ms added one-way jitter, 0%, 0.1% and 1% loss | Plot lateness and bandwidth. Find the point at which the normal targets fail. |
| Disrupted network | 2% loss, bursts of 3–6 datagrams, reorder and duplicate, 250 ms outage and one 100 ms CPU stall | Temporary holds are acceptable here. No wrong interactions or permanent divergence. Measure gap recovery and backlog. |
| Stream pressure | Late join during burn, invalid update and prolonged stall | No partial publication or silent rewind of unaffected players. |

### Streaming checks

Use [streaming](pixelfall-architecture.md#streaming-a-local-view) for all network runs.
Compare clients with the host's visible layers at matching ticks. Keep host replay as the full simulation reference.

- [x] Bound client storage, prefetch a sleeping ring, filter updates per slot and check a stale tile on reentry. Compare the local material, art and hit masks across a skipped fracture.
- [x] Predict the local controller against confirmed terrain, acknowledge numbered samples and measure view payloads at three update rates on the same beam trace.
- [ ] Compare input-to-preview and input-to-confirmation latency, corrections, queue age, CPU and socket bytes with five physical machines. Repeat in overlapping and separated views, during noisy liquid motion and under loss.
- [ ] Test command replay inside isolated regions against the stream baseline. Include merge and split costs and fall back to authoritative results when a dependency crosses the boundary.
- [x] Exercise on-demand loading from a finite in-memory map, including predictive requests, late arrivals, prop spawning and replay.
- [x] Use versioned signed world coordinates for procedural generation. Check a modified chunk through eviction, regeneration and a late join.

### Acceptance targets for normal play

| Metric | Initial target | How to measure |
|---|---|---|
| World agreement | Zero replay mismatches, missing or repeated one-shots | Compare all 108,000 host ticks against replay for a 30-minute recording. |
| Simulation cost | p99 ≤ 12 ms per tick on the host and no persistent backlog | Include hashing, solver, terrain rebuilds and frame handling. Retain 16.67 ms as the hard sustained period. |
| Presentation deadline | p99 of host work + delivery + client work ≤ 30 ms for each transmitted view | Measure end-to-end slack directly. A sum of independently measured p99 values is a different statistic. |
| Visible agreement | p99 displayed-tick skew ≤ 1 tick, no unexplained freeze longer than 2 ticks, fewer than 1 late presentation per 10,000 | Log target and actual display ticks with a synchronized test overlay. Record matching views of a shared hazard. |
| Controls | p95 input to confirmed visible action ≤ 83 ms, immediate cursor response | Stamp action IDs from input sample through presentation. Check display latency separately with video if available. |
| Live traffic | Start with < 2 Mbit/s aggregate host application downlink at steady load | Record one-second p95, 100 ms bursts, socket bytes, retransmits and queue age. Report bulk transfers separately. |

A low average RTT is insufficient. Inspect the worst bursts on the actual LAN. Never count resync freezes as smooth frames. If normal play misses the target, separate CPU overruns from late traffic, then test earlier input dispatch, paced recovery, a different buffer or player-only prediction individually. Preserve the same trace for comparisons.

## Defer until qualification

- [ ] Add [on-disk world saves](pixelfall-architecture.md#future-on-disk-world-saves).
  Flush long-frozen chunks, reclaim memory, restart the host and reload on demand.
  Verify that edits, timers and anonymous prop assets survive slot reuse and that
  waking a chunk during a write preserves newer edits.

Production Vulkan renderer, GPU simulation, general contour decomposition beyond the test pieces, full Flecs integration, elaborate generation, progression, inventory, public lobbies, WAN behavior and host migration can wait. Begin content work only after the replicated room and split-world tests pass. Keep their replays as regression tests for every new material and script binding.

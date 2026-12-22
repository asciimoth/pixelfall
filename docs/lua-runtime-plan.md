# Lua runtime extension

## Design

1. Run host scripts against the last completed world and a private copy of the next sealed frame. Let scripts replace individual slots’ inputs for that tick. Apply validated edits in emission order, then step the same C simulation used by human players. Record original inputs and lobby changes so replay runs the scripts once.
2. Expose lobby slots separately from characters. Add start, join, leave, stop and confirmed client view callbacks. Publish membership with the view. Only the host can edit the world directly. Client input uses the local action queue, sequence numbers and normal host validation.
3. Return owned Lua values on demand. Enumerate installed chunks across grids and sleeping storage, copy one tile at a time, and expose individual cell, prop and character queries. A client reads only confirmed live tiles, visible prop masks and the actors received from the host. Queries never generate terrain.
4. Add cancellable one-shot and repeating host timers driven by simulation ticks. Compare a deadline heap and a timing wheel on empty, sparse and burst workloads in C. Keep callback references alive only while scheduled. Define tie order, reentrancy and checkpoint behavior.
5. Verify with focused CPU tests, recorded playback, client visibility and multiplayer tests, a scheduler benchmark and the repository checks. Document the API, decisions and measured costs. Review the implementation against the same invariants.

## Design review before implementation

- Character placement and removal change frontier partitioning. Dispatch before partitioning, with the previous grids still intact. Use a one-tick impulse for a force so it survives solver substeps. Bind the event queue on newly created grids too. Keep departure slots immutable and acknowledge the original network action.
- A player stays in the lobby through input timeouts. Seal a separate lobby mask, including spectators, and record it when scripts run. Stream the mask independently of nearby actor data. Coalesced views report net changes. Keep timers on the host because client views may skip ticks.
- Use tick-scoped references for generated bodies whose solver IDs can change during a grid move. Retain the existing durable IDs for scripted props. Do not expose stale prefetch tiles or loading placeholders.
- Dispatch timers before the regular tick callback. Unlink or reschedule before calling Lua so cancellation, new timers and storage relocation are safe. Treat start as time zero. Never silently lose closures on checkpoint restore. Reject checkpoints with live timers and persist the observed lobby for other checkpoints.
- Keep the scripted regions benchmark separate from playable sessions. Exercise both the fixed room and signed frontier. Check callback failures, repeated slot use, replay, negative coordinates and visibility boundaries.

## Implementation review

- Verified callback order, replacement inputs, matching live and replay digests, and cancellation during dispatch in [the gameplay tests](../tests/game_play.c). The fixed room and signed frontier run the same Lua fixture. A failed timer leaves the verified tick, queued material edit and pending state uncommitted.
- Checked the ownership boundary with split solvers, a sleeping grid, a negative client origin and stale cache slots. A force addressed to one solver leaves the other solver's piece untouched. The [network test](../tests/network.sh) fills a headless client’s action queue, submits another tap on acknowledgment and verifies that the host and replay see all 33 actions in order before overriding them.
- Checked that a restored game keeps its spectators, skips startup and assigns the same timer IDs as uninterrupted play. A saved ID from a completed timer cannot cancel a new one. Both capture and restore reject pending timers.
- Tested storage growth, stale IDs, coincident deadlines across wheel revolutions, the timer limit and clock overflow in [the scheduler tests](../tests/timers.c). The [measurements](pixelfall-architecture.md#lua-timer-cost) compare the wheel and heap. The wheel reduced burst costs in the tested workloads. Bucket collisions can still cost a scan of later deadlines.
- Keep two limits explicit in the [API reference](../LUA.md#gameplay-callbacks). A client can observe only the views it receives. A live Lua closure cannot be serialized in a checkpoint. Host callbacks run again during replay from the original game files.

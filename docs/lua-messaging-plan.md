# Lua messaging

## Design

Provide small named events for gameplay and one optional public snapshot for durable values such as round scores. Scripts choose the binary payload format. C owns framing, validation, order, storage and transport. No Lua objects or functions cross a process or thread boundary. Keep the simulation usable without Lua or ENet.

- A joining client calls `game.send_host(topic, bytes)` during confirmed view callbacks. Its reliable view acknowledgment carries the batch. The host derives the sender from the connection, seals messages in slot order, and calls `game.on_client_message(slot, topic, bytes)` after membership changes. Scripts must validate the requests. The same inputs drive recorded playback.
- The host calls `game.send_client(slot, topic, bytes)` or `game.broadcast(topic, bytes)`. Each recipient retains events across skipped views. On the next confirmed view the client calls `game.on_host_message(topic, bytes)` before `game.on_view`. This keeps client presentation and responses synchronized with a confirmed view. The host runs one authoritative VM, including in solo play.
- `game.replica()` reads a public byte string. A host writes with `game.replica(bytes)`. Deliver the latest value on join and on change. Keep private checkpoint data in `game.state`. A single bounded snapshot is enough to handle late joins without retaining an event history or defining an object schema.
- The host calls `game.send_map(topic, bytes)`. The generator VM calls `game.on_main_message(topic, bytes)` before generating the associated batch. It can call `game.send_main(topic, bytes)` there or during generation. The host calls `game.on_map_message(topic, bytes)` after lobby events and before client messages. Use the existing submission and completion queues, including startup terrain and batches without tiles. Replay uses the recorded map progress.
- Bound bytes and event counts. Reject invalid roles, callback phases, recipients and arguments before enqueue. Stage output until callbacks succeed. Disconnect a viewer that cannot drain its event backlog. A worker or callback failure stops the session. Clear per-connection queues on departure.

## Implementation plan

1. Implement and test the binary message codec, per-destination budgets and ordered concatenation. Validate complete inputs before calling scripts.
2. Add protected Lua dispatch, host staging, client delivery and public snapshot access. Extend session recording, verification and checkpoint handling.
3. Carry copied messages through the map worker. Exercise startup, idle batches, generation order, delayed completion, failure and shutdown.
4. Extend the ENet view and acknowledgment envelopes. Test real client requests, targeted and broadcast replies, late joins, skipped views, slot reuse and recorded playback.
5. Document API contracts in [LUA.md](../LUA.md) and the wire and replay choices in the [architecture](pixelfall-architecture.md). Run focused tests and `make check`. Review the result against the design, including ownership and failure paths.

## Design review before implementation

- The client can only send from a confirmed view. Appending requests to its acknowledgment bounds the number of submissions between host ticks, even during a stall. Keep action retries on their own path. Validate the entire batch before accepting the acknowledgment. A missing receiver ignores valid events.
- Coalescing views must preserve event order. Append each successful host tick to each current connection before deciding whether to skip a view. Drain only on a successful send. Use connection-local storage for the last sent snapshot. Stage host output independently of transport availability so scripts see the same behavior in replay. Preflight every broadcast destination before writing any of them.
- A spectator has no avatar to despawn. If a scripted slot is reused immediately, still give the host a leave boundary. Drop requests that did not reach a seal before disconnect. Record only admitted requests, with validated remote slots, byte lengths and membership. Include the public snapshot and outgoing decisions in replay verification.
- The worker currently acknowledges empty intervals locally. A message alone must force a real batch. A request at tick N goes into delivery batch N+1. Gameplay sees replies after accepting that batch, earliest N+2. Several completions can arrive together. Startup messages are available on the first tick. Discard messages from terrain reconstruction on restore.
- Bound each sender to 32 events and 8 KiB per destination per tick, view or generator batch, with 1–63 topic bytes and up to 4 KiB of payload. Bound combined backlogs too. A slow viewer cannot backpressure host Lua. Avoid sharing mutable generator state across threads. Reject checkpoints with outstanding exchanges and require generators to reconstruct private data from configuration.

## Implementation review

- Checked both directions with two Lua clients in the [ENet recovery tests](../tests/net/recovery.c). A spectator request reaches the host and generator, a private reply reaches its sender, and both clients see broadcasts in order across omitted views. A late join receives the current replica. Reusing a slot clears both queues. A forced final view delivers its events before shutdown.
- Filled one stalled viewer's backlog while the other viewer continued receiving updates. Exceeding the limit removed only the stalled viewer, including when the final tick overflowed the queue. A malformed acknowledgment containing a valid event followed by a truncated event failed as a whole. The [codec tests](../tests/messages.c) exercise the event and byte limits independently.
- Checked worker startup, idle batches, message and tile order, callback errors and checkpoint restore in [the gameplay fixture](../tests/messaging.c). The worker rejects malformed batches before dispatch. The test fills all 64 submission slots, checks the copied replies in order and closes with work outstanding. Live catch-up leaves room for an entire reply batch before collecting another completion.
- Rebuilding terrain could fill a reply buffer with duplicate events. Reconstruction suppresses emission. Restoring a checkpoint also clears the previous tick's outgoing events. A rejected restore leaves them intact.
- Recorded and replayed a fixed room, a signed world and the two-client ENet session. The recording header checks messages from the starting terrain before gameplay consumes them. Tests reject changes to those messages, absent senders, slot zero, an empty topic and a truncated request before startup. The messaging and ENet recovery tests also passed with address and undefined behavior sanitizers.
- Remaining limits follow the delivery boundaries. Clients send from confirmed views. Late joins receive one public string. Private Lua objects and connection-specific queues stay local. Scripts must validate requests and invalidate any delayed reply that refers to a departed player.
- `make check` passed, including the five-player regions run, window tests, replay probe and Git hooks. `make test-replay` passed at both draw rates over 10,000 ticks. The network checks used local processes and simulated link faults. Physical Wi-Fi qualification remains open.

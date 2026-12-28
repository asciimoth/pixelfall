# Pixelfall engineering practices

Start with a small change you can demonstrate. Use `make run` to host or join
the local world, or `make run ARGS="--solo"` for an independent session. The
[implementation plan](docs/pixelfall-plan.md) tracks the milestones. Add a
subsystem when its first caller and test need it.

## Keep simulation independent of presentation

- Pass world state explicitly. Two worlds in one process must advance
  independently. Avoid mutable globals and shared random streams.
- Keep the clock, SDL events, and rendering in the application. One call to
  `sim_step` advances one fixed tick. A slow redraw may require several ticks.
  Camera position, frame rate, and wall time must never change a tick.
- Keep CPU modules usable from a headless test. The Makefile links `CORE`
  into every unit test. Keep the viewer and network backend in `APP` so CPU
  tests can run without SDL, Vulkan, ENet or Zstandard.
- Keep [SDL presentation][sdl] on the main thread. Treat the physical device
  queried from the SDL renderer as borrowed. If you add explicit GPU uploads,
  identify the completion signal that makes each buffer safe to reuse.
  [Presentation has separate synchronization requirements][vulkan].

## Choose between C and Lua

Use C for performance-critical work. Use Lua for customizable game behavior
outside hot paths.

- Keep physics simulation, world rendering, and network replication entirely
  in C. Lua can configure their parameters and options before they run.
- Prefer engine settings and API options for situational behavior. When it
  needs Lua logic, use an event callback or timer to avoid polling every tick.
- Use Lua for event handlers such as a character's response to damage. Lua can
  also process user input and create and manage game UI elements.
- For intensive math or operations on byte slices, prefer C helpers that
  Lua can call with a batch of data.
- Run Lua callbacks and event handlers on the server by default. Run them on
  the client only when the feature explicitly requires it, as with local game
  UI. Document each exception and why it needs to run there.
- Document every API exposed to Lua in [LUA.md](LUA.md) at the repository
  root. Update it alongside changes to settings, functions, and callbacks.
  Specify where each runs, its inputs, return values, and failure behavior.

## Write small C17 interfaces

- Pair each public module with a self-contained header. Include it first in
  its implementation. Keep private functions `static`. Follow `.clang-format`
  and use module-prefixed names such as `sim_step`.
- Pass arrays with their element count. Use `size_t` for sizes, `const` for
  read-only access, and names such as `pitch_bytes` to distinguish units.
  Check signed coordinates before converting them to array indices. Check
  ranges before narrowing values or performing signed arithmetic that could
  overflow.
- Document what a return value means. For example, `frame_encode` returns
  zero for invalid input or insufficient space. Reserve `assert` for invariants.
  Keep required work and checks on external input outside assertions.

## Own memory and handle failure

1. Give each allocation or handle one owner. State who releases it and when
   borrowed pointers expire. Use stable IDs for references that survive
   storage growth. Reacquire pointers after relocation.
2. Check [allocation arithmetic][cert] before multiplying. Reject
   `count > SIZE_MAX / sizeof *items`. Check additions separately. Handle
   zero length explicitly. For nonzero growth, store the result of
   [`realloc`][malloc] in a temporary and update the pointer and capacity
   together only after success.
3. Keep large worlds and replay histories off the stack. Reuse bounded scratch
   buffers across ticks. Reset scratch storage only after all readers finish.
   Define what happens when a queue fills so no peer silently drops an edit.
4. On failure, preserve the original diagnostic and release acquired resources
   in reverse dependency order. Use a [shared cleanup path][cleanup] when
   several exits would duplicate work. Return errors to the caller. Let the
   application decide whether to retry or exit.

## Preserve replay when adding multiplayer

Follow the [architecture](docs/pixelfall-architecture.md) as these features
land. Keep the standalone probe separate from the engine.

- Step one accepted frame per 60 Hz tick. When recording, step the same decoded
  frame that replay reads and record empty frames explicitly. Compare each
  streamed view with the host's visible layers at the same tick. Keep the last
  confirmed view during a stall.
- Encode fixed-width fields in little-endian order. Validate lengths, IDs,
  and tick ranges before applying edits. Hash canonical fields in stable
  order. Exclude pointers, struct padding, and presentation state.
- Specify traversal order, tie-breaks, and rounding. Use floor division for
  tile coordinates. With 64-cell tiles, `x = -1` maps to tile `-1`, column `63`.
  Start with one worker. Merge parallel results by stable keys and compare
  every tick against the serial run. See [Box2D on determinism][box2d].
- Give each material unit one owner across cells, body masks, and particles.
  When water moves into a particle, remove it from the grid in the same
  transfer. Test conservation after each tick.

## Verify the change

Reproduce bugs with a focused test in `tests/<module>.c`. For resource changes,
exercise partial initialization, [allocation failure][oom], cleanup, and retry.
For memory diagnostics, run this example inside `nix develop`.

```sh
mkdir -p build
cc -std=c17 -O1 -g -Isrc -fno-omit-frame-pointer \
  -fsanitize=address,undefined -fno-sanitize-recover=all \
  tests/frame.c src/frame.c -o build/frame-sanitize
./build/frame-sanitize
```

Run `make check` before submitting. For visual changes, inspect
`build/room.png` and `build/join.png`, then try `make run`.
For replay differences, find the first divergent tick and field before updating
expected digests. For performance claims, compare the same workload and build
flags on the same machine. Use `make bench-room` for the shared room and
`make bench` for the synthetic probe. Report checks actually run and any
remaining gaps.

## Put documentation where readers need it

- Update the [README](README.md) for commands, dependencies, and controls.
  Add a `##` comment to public Makefile targets so `make help` stays current.
- Document units, ownership, valid inputs, and failure behavior in headers.
  Explain invariants beside the code, such as why scanning bottom-up prevents
  a grain from moving twice.
- Record design decisions, alternatives, and evidence in the architecture
  document. Keep milestones and pass criteria in the plan. Link between them
  and distinguish proposed targets from measured results.

These practices adapt the [C review skill][c-skill], [SQLite's agent
instructions][agents], and [Diátaxis documentation skill][docs-skill] to
Pixelfall's build and tests.

[agents]: https://github.com/sqlite/sqlite/blob/master/AGENTS.md
[box2d]: https://box2d.org/posts/2024/08/determinism/
[c-skill]: https://github.com/sickn33/agentic-awesome-skills/blob/main/skills/c-pro/SKILL.md
[cert]: https://cmu-sei.github.io/secure-coding-standards/sei-cert-c-coding-standard/rules/memory-management-mem/mem35-c/
[cleanup]: https://www.kernel.org/doc/html/latest/process/coding-style.html#centralized-exiting-of-functions
[docs-skill]: https://github.com/mcollina/skills/blob/main/skills/documentation/SKILL.md
[malloc]: https://man7.org/linux/man-pages/man3/malloc.3.html
[oom]: https://www.sqlite.org/testing.html#out_of_memory_testing
[sdl]: https://wiki.libsdl.org/SDL3/SDL_RenderPresent
[vulkan]: https://docs.vulkan.org/guide/latest/swapchain_semaphore_reuse.html

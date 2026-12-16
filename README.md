# pixelfall

Cut both ends of the wooden gate above the fire. The plank falls, the tank
drains and the water puts out the flames. Pixelfall runs this 640 × 384 room at
60 ticks per second on the CPU. Play alone or with up to four friends on a
trusted LAN. Every machine simulates the same edits and checks each tick against
the host.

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
options such as `--record` and `--demo`.

Pass Pixelfall options through `ARGS`. For example,
`make run ARGS="--host 24680"` starts a host and
`make run ARGS="--headless --demo --ticks 120"` runs a short simulation without
a window.

The arrow marks your player. You start on the wooden gate and float up to the
surface. Use **A** and **D** to move, **W** to jump from land or water, and
**E** to dig under your feet. Hold **S** to dive back to the gate. Release it to
float up again. You can walk up and down sand slopes one cell at a time.

Press **F** to toggle free flight. Use **WASD** to fly and release the keys to
hover, even underwater. Rock, wood, sand and the room edges still block
movement. Fire and embers turn your player orange in either mode. **DMG** counts
ticks of contact, up to 65,535.

Pick a brush on the toolbar or use **1** sand, **2** water, **3** rock, **4**
wood, **5** fire or **6** oil. Oil floats on water. Pour more water on top and
it sinks through the oil, then spreads beneath it. Light the oil with fire to
start a chain reaction. Each blast can ignite nearby oil for the next tick. Hold
the left button to paint, the right to erase. Scroll to resize the brush.
**Space** cuts a circle of radius 16 when the cursor is in the room. Try it at
each end of the wooden gate under the center tank. **Esc** quits. Run
`build/pixelfall --hourglass` for the original demo.

The viewer needs a Wayland or X11 session and a Vulkan driver. Use
`vulkaninfo --summary` to inspect devices. For software rendering in the shell,
run `VK_DRIVER_FILES="$LAVAPIPE_ICD" make run`.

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

Joining loads the current room. **F3** shows the latest host tick, verified tick
and hash, displayed tick, active cell count, step time, round trip time,
estimated missed deadlines and outgoing application bytes per second. Compare
hashes at the same verified tick. The cursor moves immediately. The room trails
by two ticks and holds during a gap. Restart the client to rejoin after a
disconnect, expired history or verification failure. Closing the host ends play.

## Record and replay

`--record FILE` is optional in solo and host modes. Press **Esc** to finish
writing. Pixelfall waits up to 2.5 seconds for confirmation of pending edits,
jumps and flight toggles. Press **Esc** again to skip the wait. The terminal
reports any unconfirmed edits.

Use the same build for recording and playback. Protocol 2 adds player controls
and rejects older recordings. Playback is read-only. **F3** toggles the metrics
and **Esc** exits. Replay stops at the first mismatch. Add `--headless` to check
a replay at full speed without a display.

```sh
build/pixelfall --replay build/game.pfr
build/pixelfall --headless --replay build/game.pfr
```

For a scripted session, add `--demo` to any player. The **AUTO** cursor shows
the scripted brush. Hold a mouse button to take over until you release it.
Without `--demo`, a headless client watches without sending brush input.

`--ticks N` stops at world tick N. A client joining after that tick reports an
error. A headless solo run requires a tick limit. A headless host runs at 60 Hz.
Add `--loss-test` to the host to suppress isolated and burst frame sends.

## Development

Outside the shell, `nix build` produces `result/bin/pixelfall` and `nix run`
launches it. For direnv, put `use flake` in a local `.envrc` and run
`direnv allow`. The shell supplies GCC, SDL3, Vulkan headers, the loader and
validation layers, glslang, SPIR-V tools, ENet and Zstandard. Entering it
installs Git hooks. Use `make commit` for the Commitizen prompt.

Run `make fmt` to format sources and `make check` before committing. The full
check builds the viewer, checks formatting and spelling, runs linters and Git
hooks, and runs these tests without a physical display or GPU.

- `make test-unit` covers frame bytes, material movement and reactions, tile
  seams, movement, digging, oil chains, input ordering, history, replay and the
  hourglass. It prints the gate trace and compares all five players on the host,
  peer and replay for 250 ticks.
- `make test-network` checks spectator recordings, late joins and recovery from
  missing frames. It also runs four clients over
  [simulated Wi-Fi](#simulate-wi-fi) and checks their edits and final digests
  against a headless replay.
- `make test-window` checks the hourglass, automatic local sharing, toolbar
  edits, floating, flight, digging, cuts after resizing, edits at shutdown, demo
  controls and read-only playback under Xvfb with Lavapipe and Vulkan
  validation. Inspect the screenshots and logs in `build/` for `window`, `room`,
  `join` and `demo`, plus `hover.png`, `ceiling.png`, `flight.png`, `dig.png`,
  `resized.png`, `cut.png` and `replay-window.log`.
- `make test-probe` compares the standalone
  [replication probe](docs/pixelfall-probe.c) with its expected digests.

For longer checks run `make test-replay` (10,000 ticks replayed twice) and
`make bench-room` (tile skipping versus full scans and commands versus
compressed state). `make probe` and `make bench` run the separate synthetic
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

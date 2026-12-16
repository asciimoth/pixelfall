# pixelfall

Pixelfall is a C17 experiment in shared, destructible pixel worlds. The current
demo runs a small sand hourglass at 60 ticks per second on the CPU and displays
a palette-indexed image with SDL3's Vulkan renderer. See the
[architecture](docs/pixelfall-architecture.md) and
[implementation plan](docs/pixelfall-plan.md) for the multiplayer design.

## Run

On x86-64 or AArch64 Linux with Nix flakes enabled, run the following from the
repository root.

```sh
nix develop
make help
make run
```

Press **Esc** or close the window to quit. The viewer needs a Wayland or X11
session and a Vulkan driver. Use `vulkaninfo --summary` to inspect devices. For
software rendering in the shell, run `VK_DRIVER_FILES="$LAVAPIPE_ICD" make run`.

Outside the shell, `nix build` produces `result/bin/pixelfall` and `nix run`
launches it. For direnv, put `use flake` in a local `.envrc` and run
`direnv allow`.

## Development

See [Engineering practices](CONTRIBUTING.md) for C conventions, memory
ownership, simulation rules, and where to document changes.

The shell supplies GCC, SDL3, Vulkan headers, the loader and validation layers,
glslang, SPIR-V tools, ENet and Zstandard. Entering it installs Git hooks and
generates the local pre-commit configuration. Use `make commit` for the
Commitizen prompt. The commit message hook checks messages such as
`feat(view): show the sand texture`.

Run `make fmt` to format sources and `make check` before committing. The full
check builds the viewer, checks formatting and spelling, runs linters and Git
hooks, and runs these tests without a physical display or GPU.

- `make test-unit` checks that all grains pass through the hourglass without
  loss or duplication.
- `make test-window` runs the viewer under Xvfb with Lavapipe and Vulkan
  validation, checks the rendered image and sends Escape. Inspect
  `build/window.png` and `build/window.log` for diagnostics.
- `make test-probe` compares the three replay digests from the standalone
  [replication probe](docs/pixelfall-probe.c) with the documented values.

Use `make probe` to see the full experiment output and `make bench` for the
one-room and five-room CPU timings. The probe is separate from the viewer.

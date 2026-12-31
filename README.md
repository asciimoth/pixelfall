# Pixelfall

Pixelfall is an experimental C17 game engine for shared, destructible pixel
worlds. Games use Lua to define behavior and can run solo or over a LAN.

## Develop on Linux

On x86-64 or AArch64 Linux, enable Nix flakes and run these commands from the
repository root. The development shell provides the dependencies and installs
Git hooks.

```sh
nix develop
make build
pixelfall
```

`pixelfall` opens the launcher. Windowed play requires a Vulkan driver. Use
`make list` to see available games and `make run` to start the default game with
debugging enabled. Set `GAME` to a game ID or a directory containing `init.lua`.
Pass command-line options through `ARGS`.

```sh
make run GAME=./path/to/game
make run ARGS="--solo --headless --ticks 120"
```

Run `pixelfall --help` for command-line options and `make help` for all targets.

## Build for Windows

From the repository root in the [MSYS2](https://www.msys2.org/) **CLANG64**
shell, install the dependencies, build the package and run the tests.

```sh
pacman -S --needed make patch curl tar \
  mingw-w64-clang-x86_64-{clang,binutils,pkgconf,winpthreads,sdl3} \
  mingw-w64-clang-x86_64-{vulkan-headers,enet,zstd,zlib,yyjson,luajit,libpng,pango}
make -j4 windows
make test-windows
./build/windows/pixelfall.exe
```

To cross-compile on Linux, run `nix build .#windows` and copy the contents of
`result` to Windows.

## Contribute

Read the [engineering practices](CONTRIBUTING.md) before making changes. On
Linux, use `make test-unit` for CPU tests or `make test` for the full suite. Run
`make fmt` and `make check` before submitting changes.

See the [Lua API](LUA.md), [architecture](docs/pixelfall-architecture.md) and
[implementation plan](docs/pixelfall-plan.md).

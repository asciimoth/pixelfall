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

## Package for Linux and Windows

With Docker running, use `make package` inside `nix develop` on Linux. The first
build downloads the Debian build environment and Windows dependencies. It writes
two archives under `build/`.

- `pixelfall-linux-<arch>.tar.gz` targets the build machine's architecture and
  glibc 2.36 or newer.
- `pixelfall-windows-x86_64.zip` targets 64-bit Windows.

Extract the whole archive and keep the libraries and `demos/` beside `pixelfall`
or `pixelfall.exe`. Neither package requires Nix. Windowed play needs a Vulkan
driver and, on Linux, an X11 or Wayland desktop.

The package script runs every bundled demo headlessly in a clean Debian 12
container. A second container tests the launcher and default game with Xvfb and
Lavapipe. To repeat both tests on an existing archive, run
`bash tests/package.sh build/pixelfall-linux-$(uname -m).tar.gz`.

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

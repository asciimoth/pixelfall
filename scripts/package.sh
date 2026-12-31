#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."

mkdir -p build
work=$(mktemp -d "$PWD/build/package.XXXXXX")
trap 'rm -rf "$work"' EXIT
linux="pixelfall-linux-$(uname -m).tar.gz"
windows=pixelfall-windows-x86_64.zip

# Send only source files to Docker. Dereference the flake's dependency links
# so neither the build nor the resulting executable needs a mounted Nix store.
nix build .#portable-sources --out-link "$work/deps"
tar -chf - Makefile windows/build.mk src box2d-friction.patch \
    scripts/Dockerfile scripts/sdl3-vulkan.patch -C "$work" deps |
    docker build -f scripts/Dockerfile --output "$work/linux/pixelfall" -
cp -R demos "$work/linux/pixelfall/"
tar -C "$work/linux" -czf "$work/$linux" pixelfall
bash tests/package.sh "$work/$linux"

nix build .#windows --out-link "$work/cross"
mkdir "$work/windows"
cp -RL "$work/cross" "$work/windows/pixelfall"
chmod -R u+w "$work/windows/pixelfall"
# Include the same working-tree catalogue, even for games not yet tracked by Git.
rm -rf "$work/windows/pixelfall/demos"
cp -R demos "$work/windows/pixelfall/"
(cd "$work/windows" && zip -qr "$work/$windows" pixelfall)

mv "$work/$linux" "$work/$windows" build/
printf 'Created build/%s\n' "$linux" "$windows"

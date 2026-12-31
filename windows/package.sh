#!/usr/bin/env bash
set -euo pipefail
prefix=${MINGW_PREFIX:?Use an MSYS2 CLANG64 shell or the windows flake package}
out=build/windows
mkdir -p "$out/licenses" "$out/share"

# Follow only imports supplied by MSYS2. The OS supplies the system DLLs
# and SDL loads the user's Vulkan driver at runtime.
declare -A copied
copy_imports() {
    local name imports
    imports=$(objdump -p "$1" | tr -d '\r' | awk '/DLL Name:/ {print $3}')
    while read -r name; do
        if [[ -f "$prefix/bin/$name" && ! -v copied[$name] ]]; then
            copied[$name]=1
            cp "$prefix/bin/$name" "$out/"
            copy_imports "$out/$name"
        fi
    done <<< "$imports"
}

cp build/win-obj/pixelfall.exe "$out/"
copy_imports "$out/pixelfall.exe"
# Remove stale games from earlier builds before copying the catalogue.
rm -rf "$out/demos"
cp -R demos "$out/"
mkdir -p "$out/etc"
cp -R "$prefix/etc/fonts" "$out/etc/"
cp -R "$prefix/share/libthai" "$out/share/"
for lib in SDL3 brotli bzip2 cairo expat fontconfig freetype fribidi gettext-runtime glib2 \
           graphite2 harfbuzz libc++ libdatrie libffi libiconv libpng libthai libwinpthread \
           lzo2 pango pcre2 pixman yyjson zlib zstd; do
    cp -R "$prefix/share/licenses/$lib" "$out/licenses/"
done
sed -n '1,/^\*\//p' "$prefix/include/luajit-2.1/luajit.h" > "$out/licenses/LuaJIT.txt"
cp build/win-deps/box2d/LICENSE "$out/licenses/Box2D.txt"
cp build/win-deps/luautf8/LICENSE "$out/licenses/luautf8.txt"
cp build/win-deps/lpeg/lpeg.html "$out/licenses/"
cp windows/ENet.txt "$out/licenses/"
cp src/launcher/OFL.txt "$out/licenses/"

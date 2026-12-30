#!/usr/bin/env bash
set -euo pipefail

root=$(mktemp -d "$PWD/build/catalogue.XXXXXX")
trap 'chmod -f 700 "$root/blocked" || true; rm -rf "$root"' EXIT
export HOME="$root/home" XDG_DATA_HOME="$root/data" PIXELFALL_LOG_LEVEL=info
unset PIXELFALL_PATH
game="$root/bin/pixelfall"
base="$root/bin/demos"
xdg="$XDG_DATA_HOME/pixelfall/games"
home="$HOME/.pixelfall/games"
first="$root/first"
last="$root/last catalogue"
mkdir -p "$base/pf-base" "$xdg/pf-xdg" "$home/pf-home" "$first/pf-first" "$last/pf-last"
cp "$1" "$game"
cd "$root"
for dir in "$base" "$xdg" "$home" "$first" "$last"; do
    mkdir "$dir/pf-duplicate"
    echo 'error("should never run")' >"$dir/pf-duplicate/init.lua"
done
echo 'game.name = "Winner"; game.seed = 314' >"$last/pf-duplicate/init.lua"
echo 'game.name = "Direct"; game.seed = 123' >"$first/pf-duplicate/init.lua"

test "$("$game" lookup pf-base)" = "$base/pf-base"
test "$("$game" lookup pf-duplicate)" = "$home/pf-duplicate"
test "$(HOME='' "$game" lookup pf-duplicate)" = "$xdg/pf-duplicate"
mkdir -p relative/pf-relative "$root/blocked/pf-blocked"
chmod 000 "$root/blocked"
export PIXELFALL_PATH="$first;relative;;$root/missing;$last/;"
if [[ ! -r "$root/blocked" ]]; then
    PIXELFALL_PATH+="$root/blocked"
fi
mkdir "$last/pf-hidden" "$last/pf-first"
touch "$first/pf-file"
echo '{"games":["pf-duplicate","pf-last","pf-last","pf-absent"]}' >"$last/games.json"
"$game" list >names 2>warnings
if [[ ! -r "$root/blocked" ]]; then
    grep -Fq "$root/blocked" warnings
fi
chmod 700 "$root/blocked"
grep -Fq "$root/missing" warnings
grep -Fq relative warnings
grep -Fq pf-absent warnings
grep '^pf-' names | diff -u - <(printf '%s\n' pf-base pf-duplicate pf-first pf-home pf-last pf-xdg)

echo '{"name":"Shadowed"}' >"$first/pf-duplicate/game.json"
description="Explore the caves, cross the river and fly over the hills to reach the watchtower before sunset."
printf '{"name":"The Winner","description":"%s"}\n' "$description" >"$last/pf-duplicate/game.json"
echo '{' >"$first/pf-first/game.json"
"$game" list >names 2>warnings
grep -Fq "$first/pf-first/game.json" warnings
grep -A2 '^pf-duplicate' names | diff -u - <(printf '%s\n' 'pf-duplicate (The Winner)' "  $description" pf-first)
test "$("$game" lookup pf-duplicate 2>warnings)" = "$last/pf-duplicate"
test "$("$game" lookup pf-first 2>warnings)" = "$first/pf-first"
if grep -Fq game.json warnings; then exit 1; fi
if "$game" lookup pf-hidden >names 2>warnings; then exit 1; fi
test ! -s names
if "$game" run pf-hidden --headless --ticks 1 >log 2>warnings; then exit 1; fi
grep -Fq pf-hidden warnings
"$game" run pf-duplicate --headless --ticks 1 >log 2>warnings
grep -q 'Game seed=314$' log
for path in ./first/pf-duplicate "$first/pf-duplicate"; do
    "$game" run "$path" --headless --ticks 1 >log 2>warnings
    grep -q 'Game seed=123$' log
    test ! -s warnings
done

# Invalid or empty lists must never expose the other directories.
for manifest in '{' '{}' '{"games":[]}' '{"games":["pf-duplicate","../pf-hidden"]}' '{"games":[42]}'; do
    echo "$manifest" >"$last/games.json"
    test "$("$game" lookup pf-duplicate 2>warnings)" = "$first/pf-duplicate"
done

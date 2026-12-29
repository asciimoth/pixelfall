#!/usr/bin/env bash
set -euo pipefail
mkdir -p build/replication
relay=
cleanup() {
    if [[ -n $relay ]]; then
        kill "$relay" 2>/dev/null || true
        wait "$relay"
        relay=
    fi
}
trap cleanup EXIT
echo "       scene   link  view      hold stall skip  age late mask-% player  kbit/s   send   draw   peak"
for scene in {0..4}; do
    "$1" "$scene" 0 0 | grep '^RESULT'
    port=$((20000+RANDOM))
    log=build/replication/$scene.log
    "$2" "$port" 65 12 10 >"$log" 2>&1 &
    relay=$!
    for _ in {1..100}; do
        sleep .01
        if grep -q 'Listening' "$log"; then break; fi
    done
    target=$(awk '/Listening/{print $4}' "$log")
    if [[ -z $target ]]; then
        cat "$log" >&2
        exit 1
    fi
    "$1" "$scene" "$port" "$target" | grep '^RESULT'
    cleanup
done

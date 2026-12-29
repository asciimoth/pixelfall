#!/usr/bin/env bash
set -euo pipefail
if [[ $# != 2 && ( $# != 3 || $3 != --stress ) ]]; then
    echo "Usage: $0 BENCHMARK RELAY [--stress]" >&2
    exit 2
fi
dir=build/replication
profile=(65 12 10)
options=()
if [[ ${3:-} == --stress ]]; then
    dir=build/replication-stress
    profile=(100 25 50 --disrupt)
    options=(--stress)
fi
mkdir -p "$dir"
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
    if [[ ${#options[@]} == 0 ]]; then
        "$1" "$scene" 0 0 | grep '^RESULT'
    fi
    port=$((20000+RANDOM))
    log=$dir/$scene.log
    : >"$log"
    "$2" "$port" "${profile[@]}" >"$log" 2>&1 &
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
    "$1" "$scene" "$port" "$target" "${options[@]}" | grep '^RESULT'
    cleanup
    if [[ ${#options[@]} != 0 ]]; then
        # The client samples throughout the outage. The host can already
        # be waiting for ACKs, with nothing to send during the blackout.
        if ! grep -Eq '^up .*lost=[1-9][0-9]* burst=6 outage=[1-9][0-9]* reordered=[1-9][0-9]* duplicated=1$' "$log" ||
           ! grep -Eq '^down .*lost=[1-9][0-9]* burst=6 .*reordered=[1-9][0-9]* duplicated=1$' "$log"; then
            echo "Missing stress faults for scene $scene" >&2
            cat "$log" >&2
            exit 1
        fi
    fi
done

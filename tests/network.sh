#!/usr/bin/env bash
set -euo pipefail

port=$((20000 + RANDOM))
dir=build/network
mkdir -p "$dir"
pids=()
cleanup() {
    for pid in "${pids[@]}"; do
        kill "$pid" 2>/dev/null || true
    done
    cat "$dir"/*.log
}
trap cleanup EXIT

game=$1
start_host() {
    local name=$1 ticks=$2
    shift 2
    local log="$dir/$name.log"
    : >"$log"
    "$game" --headless --host "$port" --ticks "$ticks" "$@" >"$log" 2>&1 &
    pids+=("$!")
    for _ in {1..100}; do
        if grep -q "Listening on UDP $port" "$log"; then return; fi
        sleep 0.02
    done
    return 1
}

# A spectator has no brush. Its presence must leave even the recorded slot mask
# unchanged. Once it reaches tick 12, a new join cannot go back to tick 1.
start_host watch 48 --record "$dir/watch.pfr"
"$game" --headless --join 127.0.0.1 "$port" --ticks 12 >"$dir/watch-peer.log" 2>&1
grep -q '^tick=12 ' "$dir/watch-peer.log"
if "$game" --headless --join 127.0.0.1 "$port" --ticks 1 >"$dir/late.log" 2>&1; then
    exit 1
fi
grep -q 'past requested tick 1' "$dir/late.log"
wait "${pids[0]}"
pids=()
"$game" --headless --ticks 48 --record "$dir/solo.pfr" >"$dir/solo.log"
cmp "$dir/watch.pfr" "$dir/solo.pfr"

# Stop during a burst. The END message must trigger repair even without a later live frame.
start_host host 149 --demo --loss-test --record "$dir/game.pfr"
for i in {1..4}; do
    sleep 0.1
    "$game" --headless --join 127.0.0.1 "$port" --demo >"$dir/peer$i.log" 2>&1 &
    pids+=("$!")
done
for pid in "${pids[@]}"; do
    wait "$pid"
done
pids=()
"$game" --headless --replay "$dir/game.pfr" >"$dir/replay.log"
result=$(awk '/^tick=149 / {print $1, $2}' "$dir/host.log")
test -n "$result"
grep -Eq 'dropped=[1-9]' "$dir/host.log"
for i in {1..4}; do
    grep -Fq "$result " "$dir/peer$i.log"
    grep -Eq 'repairs=[1-9].*missed=[1-9].*actions=[1-9]' "$dir/peer$i.log"
done
grep -Fq "$result " "$dir/replay.log"

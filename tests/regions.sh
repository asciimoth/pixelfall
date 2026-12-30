#!/usr/bin/env bash
set -euo pipefail

export PIXELFALL_LOG_LEVEL=info

game=$1
route=$2
ticks=$3
port=$((20000 + RANDOM))
dir=build/regions-$route
mkdir -p "$dir"
pids=()
cleanup() {
    for pid in "${pids[@]}"; do
        kill "$pid" 2>/dev/null || true
    done
    wait
    cat "$dir"/*.log
}
trap cleanup EXIT
args=(run demos/default --direct --headless --regions "$route")
host_args=(--seed 57017)
if [[ $route == travel ]]; then host_args+=(--delay-load); fi
"$game" "${args[@]}" "${host_args[@]}" --host "$port" --ticks "$ticks" >"$dir/host.log" 2>&1 &
pids+=("$!")
for _ in {1..100}; do
    if grep -q ' INFO Listening on UDP ' "$dir/host.log"; then break; fi
    sleep 0.02
done
for i in {1..4}; do
    "$game" "${args[@]}" --join 127.0.0.1 "$port" >"$dir/peer$i.log" 2>&1 &
    pids+=("$!")
done
for pid in "${pids[@]}"; do wait "$pid"; done
pids=()
grep -q " INFO tick=$ticks digest=" "$dir/host.log"
grep -q " INFO regions ticks=$ticks " "$dir/host.log"
for log in "$dir"/peer{1..4}.log; do
    grep -Eq " INFO Joined as player [2-5] at tick 0 " "$log"
    grep -Eq " INFO tick=$ticks stream rx=[1-9][0-9]* .* actions=0$" "$log"
done
if [[ $route == travel ]]; then
    grep -q 'Delayed first cold load' "$dir/host.log"
    grep -q 'crossings=8095 ' "$dir/host.log"
fi

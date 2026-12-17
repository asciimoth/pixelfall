#!/usr/bin/env bash
set -euo pipefail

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
args=(--headless --regions "$route")
"$game" "${args[@]}" --host "$port" --ticks "$ticks" >"$dir/host.log" 2>&1 &
pids+=("$!")
for _ in {1..100}; do
    if grep -q '^Listening on UDP ' "$dir/host.log"; then break; fi
    sleep 0.02
done
for i in {1..4}; do
    if [[ $route == travel && $i == 4 ]]; then args+=(--delay-load); fi
    "$game" "${args[@]}" --join 127.0.0.1 "$port" >"$dir/peer$i.log" 2>&1 &
    pids+=("$!")
done
for pid in "${pids[@]}"; do wait "$pid"; done
pids=()
digest=$(grep -o "^tick=$ticks digest=[0-9a-f]*" "$dir/host.log")
for log in "$dir"/peer{1..4}.log; do
    grep -q "^$digest " "$log"
    grep -q "^regions ticks=$ticks " "$log"
done
if [[ $route == travel ]]; then
    grep -q 'Delayed first cold load' "$dir/peer4.log"
fi
# Rank whole processes by p99 so the four figures describe the same run.
awk '/^regions ticks=/ {
    split($6, p, "=")
    if (p[2] + 0 > worst) {
        worst = p[2] + 0
        sample = FILENAME " " $4 " " $5 " " $6 " " $7
    }
} END { print "Worst p99", sample }' "$dir"/{host,peer{1..4}}.log

#!/usr/bin/env bash
set -euo pipefail

unset PIXELFALL_PATH
export PIXELFALL_LOG_LEVEL=info
app=build/windows/pixelfall.exe
runner=()
if [[ -n ${WIN_RUNNER:-} ]]; then
    runner=("$WIN_RUNNER")
    export WINEPATH="Z:${PWD//\//\\}\\build\\windows"
fi
export PATH="$PWD/build/windows:$PATH"
for test in "$@"; do
    echo "Testing $test"
    "${runner[@]}" "$test"
done

run_game() {
    "${runner[@]}" "$app" "$@"
}

dir=$(mktemp -d build/windows-test.XXXXXX)
cleanup() {
    if [[ -n ${host:-} ]]; then
        kill "$host" 2>/dev/null || true
        cat "$dir/host.log"
    fi
    rm -rf "$dir"
}
trap cleanup EXIT
run_game list >"$dir/list"
grep -Fq 'default (Pixelfall)' "$dir/list"
run_game lookup default >"$dir/path"
grep -Fq 'demos\default' "$dir/path"
for demo in demos/*/; do
    name=$(basename "$demo")
    echo "Testing $name"
    run_game run "$name" --headless --ticks 10
done

# Exercise a Windows path with spaces and a non-ASCII directory, then
# replay by ID from the original working directory with a different pool.
cp -R demos/default "$dir/世界 one"
record="$dir/world.pfr"
run_game run "${dir//\//\\}\\世界 one" --direct --demo --headless --seed 42 --ticks 180 \
    --workers 4 --record "$record" >"$dir/record.log"
run_game run default --direct --headless --workers 1 --replay "$record" >"$dir/play.log"
digest=$(grep -Eo 'tick=180 digest=[0-9a-f]+' "$dir/record.log")
grep -F "$digest" "$dir/play.log"

export PIXELFALL_PORT=$((20000 + RANDOM))
run_game run default --headless --direct --local --ticks 180 >"$dir/host.log" &
host=$!
for _ in {1..100}; do
    if grep -q 'Listening on UDP' "$dir/host.log"; then break; fi
    sleep 0.05
done
grep -q 'Listening on UDP' "$dir/host.log"
run_game run default --headless --direct --local --ticks 120 >"$dir/join.log"
wait "$host"
grep -q 'Player 2 joined' "$dir/host.log"
grep -q 'Joined as player 2' "$dir/join.log"
host=

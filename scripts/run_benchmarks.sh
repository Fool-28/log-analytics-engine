#!/usr/bin/env bash
# Builds the project, generates benchmark logs, and runs lae_bench.
#   scripts/run_benchmarks.sh [WORKDIR]
# WORKDIR (default: ./bench-work) receives the build, the generated logs
# (~3 GB) and the CSV results.
set -euo pipefail
SRC="$(cd "$(dirname "$0")/.." && pwd)"
WORK="${1:-$PWD/bench-work}"
mkdir -p "$WORK/data"
cmake -S "$SRC" -B "$WORK/build" -DCMAKE_BUILD_TYPE=Release >/dev/null
cmake --build "$WORK/build" -j"$(nproc)"

gen() { [ -f "$WORK/data/$1" ] || "$WORK/build/loggen" -o "$WORK/data/$1" "${@:2}"; }
gen logs_1M.log -n 1000000
gen logs_10M.log -n 10000000
gen logs_10M_500svc.log -n 10000000 -s 500
gen logs_50M.log -n 50000000

cd "$WORK/data"
"$WORK/build/lae_bench" --reps 5 --threads 1,2,4,8 --csv "$WORK/bench_perthread.csv" \
  logs_1M.log logs_10M.log logs_10M_500svc.log logs_50M.log
"$WORK/build/lae_bench" --reps 3 --shared --threads 1,2,4,8 --csv "$WORK/bench_shared.csv" \
  logs_1M.log logs_10M.log

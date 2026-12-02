#!/bin/sh
# Short fuzzing run of one target for the ctest label `fuzz` (tests/fuzz/README.md):
#   smoke.sh <fuzz executable> <work dir> <regression dir> <seconds>
# The target's seeds and regression inputs start the corpus; the corpus and any crash stay in the work dir (build tree).
set -eu
exe=$1 work=$2 regress=$3 seconds=$4
mkdir -p "$work/corpus" "$work/artifacts"
rm -rf "$work/seeds"
IW2_FUZZ_WRITE_SEEDS="$work/seeds" "$exe"
dirs="$work/corpus $work/seeds"
# Regression inputs are hex text in the repository (tests/fuzz/README.md): libFuzzer gets the bytes.
rm -rf "$work/regress"
if [ -d "$regress" ]; then
    mkdir -p "$work/regress"
    for f in "$regress"/*.hex; do [ -f "$f" ] && xxd -r -p "$f" > "$work/regress/$(basename "$f" .hex)"; done
    dirs="$dirs $work/regress"
fi
# shellcheck disable=SC2086
exec "$exe" -max_total_time="$seconds" -timeout=20 -rss_limit_mb=4096 -malloc_limit_mb=2048 -print_final_stats=1 \
    -artifact_prefix="$work/artifacts/" $dirs

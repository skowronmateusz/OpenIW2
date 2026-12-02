#!/bin/sh
# Long fuzzing runs of the libFuzzer targets (tests/fuzz/README.md). Corpora and crash inputs are kept outside the
# repository, in the folder given by -d or IW2_FUZZ_DIR (one subfolder per target: corpus/, crashes/, seeds/, log).
#
#   tools/fuzz.sh [-b build-dir] [-d fuzz-dir] [-t seconds] [-j parallel targets] [-g] [target ...]
#
#   -b  a build configured with -DIW2_FUZZ=ON (default build-fuzz)
#   -t  seconds per target (default 600)
#   -j  targets run at the same time (default 4)
#   -g  also start the corpora of some targets from the game's own files in $IW2_MAIN (copied into the fuzz folder only;
#       inputs found from them may contain game data and must never be committed: reduce a crash to a synthetic input)
#   no target names: every fuzz_* executable of the build
set -eu
build=build-fuzz dir=${IW2_FUZZ_DIR:-} seconds=600 jobs=4 game=0
while getopts b:d:t:j:g opt; do
    case $opt in
    b) build=$OPTARG ;; d) dir=$OPTARG ;; t) seconds=$OPTARG ;; j) jobs=$OPTARG ;; g) game=1 ;;
    *) sed -n '2,15p' "$0"; exit 2 ;;
    esac
done
shift $((OPTIND - 1))
[ -n "$dir" ] || { echo "fuzz.sh: give the fuzz folder with -d or IW2_FUZZ_DIR (outside the repository)" >&2; exit 2; }
case $(cd "$dir" 2>/dev/null && pwd -P || echo "$dir") in
"$(git rev-parse --show-toplevel 2>/dev/null || echo /nonexistent)"*) echo "fuzz.sh: the fuzz folder must be outside the repository" >&2; exit 2 ;;
esac
if [ $# -eq 0 ]; then
    set -- $(cd "$build" && ls fuzz_* | grep -v '\.' | sed 's/^fuzz_//')
fi

# Game files as extra seeds (-g): name pattern in the .iwd packs and a prefix byte the target expects before them.
game_seeds() {  # target outdir
    [ "$game" = 1 ] && [ -n "${IW2_MAIN:-}" ] || return 0
    case $1 in
    xanim) pat='xanim/*' pre= ;; material) pat='materials/*' pre= ;; iwi) pat='images/*.iwi' pre= ;;
    menu) pat='ui*/*.menu' pre= ;; gsc) pat='maps/*.gsc' pre= ;; str) pat='localizedstrings/*.str' pre='\000' ;;
    xmodel) pat='xmodel/*' pre='\001\000\000' ;; *) return 0 ;;
    esac
    mkdir -p "$2"
    n=0
    for pack in "$IW2_MAIN"/iw_*.iwd; do
        for f in $(unzip -Z1 "$pack" "$pat" 2>/dev/null | head -40); do
            n=$((n + 1))
            { printf "$pre"; unzip -p "$pack" "$f"; } | head -c 1000000 > "$2/game-$n"
        done
        [ $n -ge 120 ] && break
    done
}

run_one() {
    t=$1 exe=$build/fuzz_$1 w=$dir/$1
    mkdir -p "$w/corpus" "$w/crashes"
    rm -rf "$w/seeds"
    IW2_FUZZ_WRITE_SEEDS="$w/seeds" "$exe"
    game_seeds "$t" "$w/game-seeds"
    extra=
    if [ -d "tests/fuzz/regress/$t" ]; then  # hex text in the repository (tests/fuzz/README.md)
        rm -rf "$w/regress" && mkdir -p "$w/regress"
        for f in tests/fuzz/regress/"$t"/*.hex; do xxd -r -p "$f" > "$w/regress/$(basename "$f" .hex)"; done
        extra="$w/regress"
    fi
    [ -d "$w/game-seeds" ] && extra="$extra $w/game-seeds"
    start=$(date +%s)
    # shellcheck disable=SC2086
    # Fork mode keeps going after a crash, timeout or out-of-memory input (each is saved in crashes/).
    nice "$exe" -fork=1 -ignore_crashes=1 -ignore_timeouts=1 -ignore_ooms=1 -max_total_time="$seconds" -timeout=20 \
        -rss_limit_mb=4096 -malloc_limit_mb=2048 -print_final_stats=1 \
        -artifact_prefix="$w/crashes/" "$w/corpus" "$w/seeds" $extra > "$w/log" 2>&1 && rc=0 || rc=$?
    echo "$t: exit $rc after $(( $(date +%s) - start )) s, corpus $(ls "$w/corpus" | wc -l | tr -d ' '), crashes $(ls "$w/crashes" | wc -l | tr -d ' ')"
}

running=0
for t in "$@"; do
    run_one "$t" &
    running=$((running + 1))
    if [ $running -ge "$jobs" ]; then wait; running=0; fi
done
wait

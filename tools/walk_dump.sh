#!/usr/bin/env bash
# Run svlsp's walker (tools/walk_dump) on the parser generated from a grammar
# and print everything it records: diff two grammars' dumps to check that a
# grammar change kept the walker's API (plan.md §6.33 C2). Builds
# tools/walk_dump/ for the grammar (once per grammar or walker edit) in
# build/walk_dump/<name>; the preprocessed UVM comes from
# tools/grammar_profile.sh.
#
#   tools/walk_dump.sh [--grammar FILE] [--input slice|uvm|FILE] [-- --ll|--sll]
#
#   --grammar FILE  default lib/svfront/grammar/Sv.g4
#   --input         as tools/grammar_profile.sh (default slice)
#   --ll / --sll    one prediction mode (default: svlsp's two-stage parse)
#
# Examples:
#   tools/walk_dump.sh -- --ll > main.txt
#   tools/walk_dump.sh --grammar /tmp/Sv_e1.g4 -- --sll > e1.txt
set -euo pipefail
source "$(dirname "${BASH_SOURCE[0]}")/svfront-tools-env.sh"

grammar="$SVFRONT_DIR/grammar/Sv.g4"
input=slice
while [[ $# -gt 0 ]]; do
    case "$1" in
        --grammar) grammar="$(realpath "$2")"; shift 2 ;;
        --input)   input="$2"; shift 2 ;;
        --)        shift; break ;;
        *)         echo "unknown option: $1" >&2; exit 2 ;;
    esac
done
name="$(basename "$grammar" .g4)"
[[ "$grammar" == "$SVFRONT_DIR/grammar/Sv.g4" ]] && name=main
build="$SVFRONT_OUT_DIR/walk_dump/$name"

cxx="${CXX:-$(sed -n 's/^CMAKE_CXX_COMPILER:[A-Z]*=//p' "$SVFRONT_BUILD_DIR/CMakeCache.txt" 2>/dev/null || true)}"
compiler_args=()
[[ -n "$cxx" ]] && compiler_args=(-DCMAKE_CXX_COMPILER="$cxx")
# A tree configured from another source directory (the tools before
# plan.md §6.47 S4 lived elsewhere) can't be reconfigured: start it over.
home="$(sed -n 's/^CMAKE_HOME_DIRECTORY:INTERNAL=//p' "$build/CMakeCache.txt" 2>/dev/null || true)"
[[ -z "$home" || "$home" == "$root/tools/walk_dump" ]] || rm -rf "$build"
cmake -S "$root/tools/walk_dump" -B "$build" -DCMAKE_BUILD_TYPE=Release \
    "${compiler_args[@]}" -DSVFRONT_ROOT="$SVFRONT_DIR" \
    -DSV_GRAMMAR="$grammar" -DSVFRONT_BUILD_DIR="$SVFRONT_BUILD_DIR" >/dev/null
cmake --build "$build" --target walk_dump -j"$(nproc)" >/dev/null

slice=()
case "$input" in
    slice) file="$("$root/tools/grammar_profile.sh" --input uvm --prepare)"; slice=(--slice 12500) ;;
    uvm)   file="$("$root/tools/grammar_profile.sh" --input uvm --prepare)" ;;
    *)     file="$input" ;;
esac
exec "$build/walk_dump" "${slice[@]}" "$@" "$file"

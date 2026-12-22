#!/usr/bin/env bash
# Profile the parser generated from a grammar on preprocessed UVM
# (plan.md §6.33 C2). Builds tools/ for the grammar (once per grammar edit),
# preprocesses UVM once, then runs grammar_profile.
#
#   tools/grammar_profile.sh [--grammar FILE] [--input slice|uvm|FILE] [--prepare]
#                            [-- ARGS...]
#
#   --grammar FILE  grammar to profile (default grammar/Sv.g4); each grammar
#                   file gets its own build tree, $OUT/grammar_profile/<name>
#   --input         slice: UVM cut after the first `endclass` at or after
#                   line 12500 (default; the T2 slice); uvm: all of UVM;
#                   or a preprocessed file
#   --prepare       build and preprocess, print the input file (for slice:
#                   the whole preprocessed UVM) and exit
#   ARGS            passed to grammar_profile: --sll --profile --top N
#                   --tsv FILE --repeat N --errors N --sort ctx --where D,...
#                   --list (see profile_main.cpp)
#
# Environment:
#   SVFRONT_BUILD_DIR       build tree whose ANTLR runtime is reused (default
#                           build/release); its compiler builds the tools
#                           unless $CXX is set
#   SVFRONT_OUT_DIR         where the build trees and the preprocessed UVM
#                           go (default build)
#   SVFRONT_UVM_CORPUS_DIR  UVM-core src/ (SVLSP_UVM_CORPUS_DIR is still
#                           read); preprocessed with UVM_NO_DPI
#
# Examples:
#   tools/grammar_profile.sh -- --profile                 # LL, slice, top decisions
#   tools/grammar_profile.sh --input uvm -- --sll --errors 0
#   tools/grammar_profile.sh --grammar /tmp/Sv_e1.g4 -- --profile --tsv e1.tsv
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
grammar="$root/grammar/Sv.g4"
input=slice
prepare=false
while [[ $# -gt 0 ]]; do
    case "$1" in
        --grammar) grammar="$(realpath "$2")"; shift 2 ;;
        --input)   input="$2"; shift 2 ;;
        --prepare) prepare=true; shift ;;
        --)        shift; break ;;
        *)         echo "unknown option: $1" >&2; exit 2 ;;
    esac
done

rt_build="${SVFRONT_BUILD_DIR:-$root/build/release}"
uvm="${SVFRONT_UVM_CORPUS_DIR:-${SVLSP_UVM_CORPUS_DIR:-/home/martin/src/verilator_test/uvm-core/src}}"
out="${SVFRONT_OUT_DIR:-$root/build}/grammar_profile"
name="$(basename "$grammar" .g4)"
[[ "$grammar" == "$root/grammar/Sv.g4" ]] && name=main
build="$out/$name"

# A reused runtime is linked as a static library, so build with the compiler
# its tree was configured with ($CXX overrides).
cxx="${CXX:-$(sed -n 's/^CMAKE_CXX_COMPILER:[A-Z]*=//p' "$rt_build/CMakeCache.txt" 2>/dev/null || true)}"
compiler_args=()
[[ -n "$cxx" ]] && compiler_args=(-DCMAKE_CXX_COMPILER="$cxx")

# A tree configured from another source directory (the tools before
# plan.md §6.47 S4 lived elsewhere) can't be reconfigured: start it over.
home="$(sed -n 's/^CMAKE_HOME_DIRECTORY:INTERNAL=//p' "$build/CMakeCache.txt" 2>/dev/null || true)"
[[ -z "$home" || "$home" == "$root/tools" ]] || rm -rf "$build"
cmake -S "$root/tools" -B "$build" -DCMAKE_BUILD_TYPE=Release \
    "${compiler_args[@]}" \
    -DSV_GRAMMAR="$grammar" -DSVFRONT_BUILD_DIR="$rt_build" >/dev/null
cmake --build "$build" --target grammar_profile pp_dump -j"$(nproc)" >/dev/null

pp="$out/uvm.pp.sv"
if [[ ! -s "$pp" && ( "$input" == slice || "$input" == uvm ) ]]; then
    "$build/pp_dump" -I "$uvm" -D UVM_NO_DPI "$uvm/uvm.sv" > "$pp.tmp" 2> "$pp.log"
    mv "$pp.tmp" "$pp"
fi

slice=()
case "$input" in
    slice) file="$pp"; slice=(--slice 12500) ;;
    uvm)   file="$pp" ;;
    *)     file="$input" ;;
esac
if $prepare; then
    echo "$file"
    exit 0
fi
exec "$build/grammar_profile" "${slice[@]}" "$@" "$file"

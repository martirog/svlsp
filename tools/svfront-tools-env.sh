# Sourced by svlsp's wrappers around svfront's grammar tools
# (tools/grammar_profile.sh, tools/sv_tests_compare.sh, tools/walk_dump.sh):
# where svfront is, and svlsp's defaults for the tools' environment.
#
#   SVFRONT_DIR        the svfront checkout (§6.47 S6 changes this line)
#   SVFRONT_BUILD_DIR  the build whose ANTLR runtime the tools reuse:
#                      svlsp's release build (SVLSP_BUILD_DIR still read)
#   SVFRONT_OUT_DIR    svlsp's build/ (build/grammar_profile, build/sv_tests)
#   CXX                with no build to take the compiler from,
#                      tools/find-cxx20.sh picks one
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SVFRONT_DIR="$root/lib/svfront"
export SVFRONT_BUILD_DIR="${SVFRONT_BUILD_DIR:-${SVLSP_BUILD_DIR:-$root/build/release}}"
export SVFRONT_OUT_DIR="${SVFRONT_OUT_DIR:-$root/build}"
if [[ -z "${CXX:-}" && ! -f "$SVFRONT_BUILD_DIR/CMakeCache.txt" ]]; then
    CXX="$("$root/tools/find-cxx20.sh" | sed -n 's/^-DCMAKE_CXX_COMPILER=//p')"
    [[ -n "$CXX" ]] || exit 1
    export CXX
fi

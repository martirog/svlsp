#!/usr/bin/env bash
# svfront's grammar profiler (lib/svfront/tools/grammar_profile.sh; see its
# usage) with svlsp's defaults: the ANTLR runtime from build/release, the
# build trees in build/grammar_profile (tools/svfront-tools-env.sh).
# svlsp's walker on a grammar's parser (the old --walk-dump) is
# tools/walk_dump.sh.
set -euo pipefail
source "$(dirname "${BASH_SOURCE[0]}")/svfront-tools-env.sh"
for a in "$@"; do
    [[ "$a" == -- ]] && break
    if [[ "$a" == --walk-dump ]]; then
        echo "--walk-dump is now tools/walk_dump.sh [--grammar FILE] [--input ...] [-- --ll|--sll]" >&2
        exit 2
    fi
done
exec "$SVFRONT_DIR/tools/grammar_profile.sh" "$@"

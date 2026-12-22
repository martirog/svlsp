#!/usr/bin/env bash
# svfront's sv-tests grammar comparison (lib/svfront/tools/sv_tests_compare.sh;
# see its usage) with svlsp's defaults: results in build/sv_tests
# (tools/svfront-tools-env.sh). Run it before committing a grammar change.
set -euo pipefail
source "$(dirname "${BASH_SOURCE[0]}")/svfront-tools-env.sh"
exec "$SVFRONT_DIR/tools/sv_tests_compare.sh" "$@"

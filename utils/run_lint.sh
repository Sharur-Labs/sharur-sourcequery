#!/usr/bin/env bash
# Local copy of the "Lint" CI workflow (.github/workflows/lint.yml): run clang-tidy
# over the sources with the rules in .clang-tidy. CI uses clang-tidy 18; findings
# can differ between versions, so set CLANG_TIDY (e.g. CLANG_TIDY=clang-tidy-18) to
# match it exactly.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."

"${CLANG_TIDY:-clang-tidy}" --config-file=.clang-tidy *.cpp --

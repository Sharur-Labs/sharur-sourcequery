#!/usr/bin/env bash
# Local copy of the "Unit tests" CI workflow (.github/workflows/unit.yml): build the
# unit tests, then run each suite even if another one fails.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."

make -j"$(nproc)" unit

failed=()
for suite in args_test utils_test native_test; do
  echo "==> $suite"
  build/tests/unit/"$suite" || failed+=("$suite")
done

if ((${#failed[@]})); then
  echo "Failed: ${failed[*]}" >&2
  exit 1
fi
echo "All unit tests passed."
make -j"$(nproc)" benchmark

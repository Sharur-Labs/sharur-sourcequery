#!/usr/bin/env bash
# Local copy of the "Smoke tests" CI workflow (.github/workflows/smoke.yml): build the
# binary and the smoke tests, then run the smoke tests.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."

make -j"$(nproc)" smoke
build/tests/smoke/smoke_test

#!/usr/bin/env bash
# Local copy of the "Unit tests" CI workflow (.github/workflows/unit.yml): build the
# native unit tests, then run them.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."

make -j"$(nproc)" unit

build/tests/unit/native_test
make -j"$(nproc)" benchmark

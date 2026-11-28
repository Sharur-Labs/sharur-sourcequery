#!/usr/bin/env bash
# Local copy of the "Build" CI workflow (.github/workflows/build.yml): build the binary
# with each compiler in CI's matrix, carrying on if one fails. Each compiler gets its
# own build directory (build/g++, build/clang++) so their objects don't mix.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."

failed=()
for compiler in g++ clang++; do
  echo "==> Build ($compiler)"
  make -j"$(nproc)" CXX="$compiler" BUILD="build/$compiler" || failed+=("$compiler")
done

if ((${#failed[@]})); then
  echo "Build failed with: ${failed[*]}" >&2
  exit 1
fi
echo "Build succeeded with every compiler."

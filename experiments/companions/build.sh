#!/usr/bin/env bash
set -euo pipefail

here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
repo=$(cd -- "$here/../.." && pwd)
make -C "$repo" -j2 build/sourcequery

objects=()
for source in "$repo"/native/*.cpp; do
  objects+=("$repo/build/obj/native/$(basename -- "${source%.cpp}").o")
done

"${CXX:-c++}" -std=c++17 -Wall -Wextra -Wpedantic -O2 -pthread -I"$repo/native" \
  "$here/companions.cpp" "${objects[@]}" "$repo/build/obj/deps/libgrammars.a" \
  -L"$repo/build/deps/sqlite" -lsqlite3 -o "$repo/build/companions"

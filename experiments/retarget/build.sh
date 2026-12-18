#!/usr/bin/env bash
set -euo pipefail

if [[ $# != 1 ]]; then
  printf 'Usage: %s OUTPUT_BINARY\n' "$0" >&2
  exit 2
fi

experiment=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
repo=$(cd -- "$experiment/../.." && pwd)
build=${RETARGET_BUILD_DIR:-$repo/build}
mkdir -p -- "$build"
build=$(cd -- "$build" && pwd)
sqlite=${SQLITE_DIR:-$build/deps/sqlite}
if [[ $sqlite != /* ]]; then
  sqlite="$repo/$sqlite"
fi
compiler=${CXX:-c++}

make -C "$repo" BUILD="$build" SQLITE_DIR="$sqlite" CXX="$compiler" "$build/sourcequery" >&2
native_objects=()
for source in "$repo"/native/*.cpp; do
  name=${source##*/}
  native_objects+=("$build/obj/native/${name%.cpp}.o")
done
"$compiler" -std=c++17 -O2 -Wall -Wextra -Wpedantic -Werror -I "$repo/native" \
  "$experiment/retarget.cpp" "${native_objects[@]}" \
  "$build/obj/deps/libgrammars.a" -L "$sqlite" -lsqlite3 -o "$1"

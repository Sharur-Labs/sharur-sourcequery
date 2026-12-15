#!/usr/bin/env bash
set -euo pipefail

if [[ $# != 2 ]]; then
  printf 'Usage: %s NEW_FIXTURE_DIRECTORY FILE_COUNT\n' "$0" >&2
  exit 2
fi

utils=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
repo=$(cd -- "$utils/.." && pwd)
build=${SCALE_BUILD_DIR:-$repo/build}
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

scratch=$(mktemp -d)
trap 'rm -rf -- "$scratch"' EXIT
"$compiler" -std=c++17 -pthread -O2 -Wall -Wextra -Wpedantic -Werror -I "$repo/native" \
  "$utils/scale_benchmark.cpp" "${native_objects[@]}" \
  "$build/obj/deps/libgrammars.a" -L "$sqlite" -lsqlite3 -o "$scratch/scale_benchmark"
"$scratch/scale_benchmark" "$@"

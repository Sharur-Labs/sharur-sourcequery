#!/usr/bin/env bash
set -euo pipefail

experiment=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
repository=$(cd -- "$experiment/../.." && pwd)
compiler=${CXX:-c++}
sqlite_dir=${SQLITE_DIR:-"$repository/build/deps/sqlite"}

make -C "$repository" CXX="$compiler" SQLITE_DIR="$sqlite_dir" build/sourcequery

objects=()
for source in "$repository"/native/*.cpp; do
  name=${source##*/}
  objects+=("$repository/build/obj/native/${name%.cpp}.o")
done

"$compiler" -std=c++17 -Wall -Wextra -Wpedantic -Werror -I"$repository/native" \
  "$experiment/main.cpp" "${objects[@]}" "$repository/build/obj/deps/libgrammars.a" \
  -L"$sqlite_dir" -lsqlite3 -o "$repository/build/sourcequery-routes"

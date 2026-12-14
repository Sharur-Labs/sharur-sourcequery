#!/bin/sh
set -eu

here=$(CDPATH='' cd -P "$(dirname "$0")" && pwd)
root=$(CDPATH='' cd -P "$here/../.." && pwd)
cd "$root"

set --
for source in native/*.cpp; do
    [ "$source" != native/flow.cpp ] || continue
    set -- "$@" "build/obj/${source%.cpp}.o"
done
grammars=build/obj/deps/libgrammars.a
sqlite_dir=${SQLITE_DIR:-build/deps/sqlite}
make "$@" "$grammars" "SQLITE_DIR=$sqlite_dir"
"${CXX:-c++}" -std=c++17 -O2 -Wall -Wextra -Werror -D_GLIBCXX_ASSERTIONS \
    "$here/anchor.cpp" "$@" "$grammars" -L"$sqlite_dir" -lsqlite3 -o build/anchor
printf '\n%s\n' "$root/build/anchor"

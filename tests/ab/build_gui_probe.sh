#!/usr/bin/env bash
set -euo pipefail

if [[ $# -ne 3 ]]; then
  echo "Usage: $0 CHECKOUT PROBE.cpp OUTPUT" >&2
  exit 2
fi
checkout=$(realpath "$1")
probe=$(realpath "$2")
output=$(realpath -m "$3")
cd "$checkout"

# Link the same production objects as the Qt Window test. Recompile the small
# driver against each checkout's headers so it uses the matching Window ABI.
read -r -a qt_flags <<< "$(pkg-config --cflags --libs Qt6Widgets Qt6Test)"
objects=(build/obj/gui/fonts.o)
for source in gui/*.cpp native/*.cpp; do
  if [[ $source != gui/main.cpp ]]; then
    objects+=("build/obj/${source%.cpp}.o")
  fi
done

"${CXX:-c++}" -std=c++17 -O2 -Wall -Wextra -fPIC -pthread -Igui -Inative "$probe" \
  "${objects[@]}" build/obj/deps/libgrammars.a -Lbuild/deps/sqlite -lsqlite3 \
  "${qt_flags[@]}" -o "$output"

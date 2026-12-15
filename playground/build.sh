#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
work=build/playground
mkdir -p "$work/sqlite"
# The npm source archive contains the SQLite amalgamation. No npm scripts run.
archive="$work/sqlite.tgz"
hash=71e2d66a44dafc35649ff82742cf4908557fc31841108d19703b74b7065c0293
if [[ ! -f "$archive" ]] || ! echo "$hash  $archive" | sha256sum -c --status; then
  curl --retry 3 -fsSL https://registry.npmjs.org/better-sqlite3/-/better-sqlite3-11.10.0.tgz -o "$archive"
  echo "$hash  $archive" | sha256sum -c -
fi
tar -xzf "$archive" --strip-components=3 -C "$work/sqlite" package/deps/sqlite3/{sqlite3.h,sqlite3.c}
make -f playground/web.mk -j"${JOBS:-3}" BUILD="$work" DEPS=build/deps \
  CC=emcc CXX=em++ AR=emar SQLITE_DIR="$work/sqlite" \
  CXXFLAGS="-std=c++17 -O2 -fexceptions" "$work/engine.js" "$work/hosted.js" "$work/hosted.wasm"
python3 playground/bundle.py

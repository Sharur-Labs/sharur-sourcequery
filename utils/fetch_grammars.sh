#!/usr/bin/env bash
# Fetch the C runtime and generated grammar sources. No generator is needed.
set -euo pipefail
deps=$1
lock="$(dirname "${BASH_SOURCE[0]}")/grammars.lock"
mkdir -p "$deps"
while read -r name version digest; do
  source_dir="$deps/$name"
  stamp="$source_dir/.verified"
  if [[ -f "$stamp" && $(<"$stamp") == "$digest" ]]; then
    continue
  fi
  archive="$deps/$name-$version.tar.gz"
  curl --retry 3 -fsSL "https://codeload.github.com/tree-sitter/$name/tar.gz/refs/tags/v$version" -o "$archive"
  echo "$digest  $archive" | sha256sum --check --quiet -
  mkdir -p "$source_dir"
  tar -xzf "$archive" -C "$source_dir" --strip-components=1
  printf '%s\n' "$digest" > "$stamp"
done < "$lock"

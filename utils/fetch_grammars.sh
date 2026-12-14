#!/usr/bin/env bash
# Fetch the C runtime and generated grammar sources. No generator is needed.
set -euo pipefail
deps=$1
lock="$(dirname "${BASH_SOURCE[0]}")/grammars.lock"
mkdir -p "$deps"
stage=$(mktemp -d "$deps/.fetch.XXXXXXXX")
trap 'rm -rf -- "$stage"' EXIT
while read -r name version digest; do
  source_dir="$deps/$name"
  stamp="$source_dir/.verified"
  if [[ -f "$stamp" && $(<"$stamp") == "$digest" ]]; then
    continue
  fi
  archive="$stage/$name.tar.gz"
  curl --retry 3 -fsSL "https://codeload.github.com/tree-sitter/$name/tar.gz/refs/tags/v$version" -o "$archive"
  echo "$digest  $archive" | sha256sum --check --quiet -
  mkdir "$stage/new"
  tar -xzf "$archive" -C "$stage/new" --strip-components=1
  printf '%s\n' "$digest" > "$stage/new/.verified"

  # Never mix files from different grammar versions. The old tree remains
  # usable until the replacement is fully extracted on the same filesystem.
  if [[ -e "$source_dir" ]]; then
    mv "$source_dir" "$stage/$name.old"
  fi
  if ! mv "$stage/new" "$source_dir"; then
    if [[ -e "$stage/$name.old" ]]; then
      mv "$stage/$name.old" "$source_dir"
    fi
    exit 1
  fi
done < "$lock"

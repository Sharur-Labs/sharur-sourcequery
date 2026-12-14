#!/usr/bin/env bash
set -euo pipefail

here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
binary=${1:-"$here/../../build/companions"}
temp=$(mktemp -d)
trap 'rm -rf -- "$temp"' EXIT
repo="$temp/demo repository"
range=$("$here/fixture.sh" "$repo")
read -r base tip <<< "$range"
"$binary" "$repo" 'greeting cards/compose.js' "$base" "$tip"

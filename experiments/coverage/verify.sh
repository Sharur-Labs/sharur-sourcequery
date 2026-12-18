#!/usr/bin/env bash
set -euo pipefail

if [[ $# -gt 1 ]]; then
  printf 'Usage: %s [COVERAGE_BINARY]\n' "$0" >&2
  exit 2
fi

experiment=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
temp=$(mktemp -d)
trap 'rm -rf -- "$temp"' EXIT
binary=${1:-$temp/coverage}
if [[ $# == 0 ]]; then
  "$experiment/build.sh" "$binary"
fi

make_fixture() {
  local root=$1 calls=$2 i
  mkdir -p -- "$root/node_modules"
  {
    printf 'export function show() {\n  render("card"); render("card");\n'
    for ((i=2; i<calls; i++)); do
      printf '  render("card");\n'
    done
    printf '  Render("case");\n  canvas.render("qualified");\n}\n'
  } > "$root/batch.js"
  cat > "$root/broken.js" <<'JS'
export function preview() {
  render("partial");
}
const unfinished = ;
JS
  printf '\377\n' > "$root/invalid.js"
  printf 'function ignored() { render("ignored"); }\n' > "$root/node_modules/ignored.js"
  printf 'render("text file");\n' > "$root/notes.txt"
}

make_fixture "$temp/large" 1004
make_fixture "$temp/exact" 999

"$binary" "$temp/large" render > "$temp/large.tsv" 2> "$temp/large.log"
"$binary" "$temp/large" render 257 > "$temp/small-pages.tsv" 2> "$temp/small-pages.log"
"$binary" "$temp/exact" render > "$temp/exact.tsv" 2> "$temp/exact.log"
"$binary" "$temp/large" absent > "$temp/zero.tsv" 2> "$temp/zero.log"

cmp "$temp/large.tsv" "$temp/small-pages.tsv"
awk -F '\t' '
  NR == 2 && !($1 == "batch.js" && $2 == 2 && $3 == 3) { exit 1 }
  NR == 3 && !($1 == "batch.js" && $2 == 2 && $3 == 19) { exit 1 }
  NR > 1 && (NF != 6 || $5 != "render" || seen[$6]++) { exit 1 }
  END { if (NR != 1006 || $1 != "broken.js") exit 1 }
' "$temp/large.tsv"

grep -Fxq 'Indexed files: 2' "$temp/large.log"
grep -Fxq 'Indexed matches: 1005' "$temp/large.log"
grep -Fxq 'Page 1: 1000 returned, 5 remaining' "$temp/large.log"
grep -Fxq 'Page 2: 5 returned, 0 remaining' "$temp/large.log"
grep -Fxq 'Returned: 1005 of 1005 indexed matches' "$temp/large.log"
grep -Fxq 'Partial parse paths: 1' "$temp/large.log"
grep -Fxq '  broken.js: 1 indexed match' "$temp/large.log"
grep -Fxq 'Discovery skip warnings: 1' "$temp/large.log"
grep -Fxq 'warning: skipping invalid.js: source is not UTF-8' "$temp/large.log"
grep -Fxq 'Page 4: 234 returned, 0 remaining' "$temp/small-pages.log"

[[ $(wc -l < "$temp/exact.tsv") == 1001 ]]
grep -Fxq 'Page 1: 1000 returned, 0 remaining' "$temp/exact.log"
grep -Fxq 'Returned: 1000 of 1000 indexed matches' "$temp/exact.log"
[[ $(grep -c '^Page ' "$temp/exact.log") == 1 ]]

printf 'Path\tLine\tColumn\tFunction\tCallee\tCall ID\n' > "$temp/header.tsv"
cmp "$temp/header.tsv" "$temp/zero.tsv"
grep -Fxq 'Indexed matches: 0' "$temp/zero.log"
grep -Fxq 'Returned: 0 of 0 indexed matches' "$temp/zero.log"
grep -Fxq '  broken.js: 0 indexed matches' "$temp/zero.log"
if grep -q '^Page ' "$temp/zero.log"; then
  printf 'An empty result reported a page.\n' >&2
  exit 1
fi

cat "$temp/large.log"
printf 'Verified 1005 matches, same-line calls, the exact cap, empty results, and partial coverage.\n'

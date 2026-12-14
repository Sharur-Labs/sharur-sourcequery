#!/usr/bin/env bash
set -euo pipefail

if [[ $# -gt 1 ]]; then
  printf 'Usage: %s [RETARGET_BINARY]\n' "$0" >&2
  exit 2
fi

experiment=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
temp=$(mktemp -d)
trap 'rm -rf -- "$temp"' EXIT
binary=${1:-$temp/retarget}
if [[ $# == 0 ]]; then
  "$experiment/build.sh" "$binary"
fi

before="$experiment/fixtures/snapshot"
snapshot() {
  local name=$1 module=$2
  cp -R -- "$before" "$temp/$name"
  sed "1s|\./morning\.js|$module|" "$before/app.js" > "$temp/$name/app.js"
}

snapshot after ./evening.js
snapshot missing ./not-in-snapshot.js
snapshot ambiguous ./choice
snapshot edited ./evening.js
sed 's/render("Mira")/render("Nico")/' "$temp/after/app.js" > "$temp/edited/app.js"

diff -r --exclude=app.js "$before" "$temp/after"
diff -u <(tail -n +2 "$before/app.js") <(tail -n +2 "$temp/after/app.js")
"$binary" "$before" "$temp/after" > "$temp/after.tsv"
"$binary" "$before" "$before" > "$temp/same.tsv"
"$binary" "$before" "$temp/missing" > "$temp/missing.tsv"
"$binary" "$before" "$temp/ambiguous" > "$temp/ambiguous.tsv"
"$binary" "$before" "$temp/edited" > "$temp/edited.tsv"

mkdir "$temp/typed-before" "$temp/typed-after"
cat > "$temp/typed-before/app.ts" <<'TS'
function display(label: string): string {
  return label;
}

export function preview(): string {
  return display("Mira");
}
TS
cp "$temp/typed-before/app.ts" "$temp/typed-after/app.ts"
cp -R -- "$before" "$temp/moved"
mv -- "$temp/moved/app.js" "$temp/moved/preview.js"

"$binary" "$temp/typed-before" "$temp/typed-after" > "$temp/typed.tsv" 2> "$temp/typed.err"
"$binary" "$temp/typed-before" "$before" > "$temp/no-before.tsv" 2> "$temp/no-before.err"
"$binary" "$before" "$temp/typed-after" > "$temp/no-after.tsv" 2> "$temp/no-after.err"
"$binary" "$before" "$temp/moved" > "$temp/moved.tsv" 2> "$temp/moved.err"

printf 'Decision\tCall site\tCallee\tBefore\tAfter\n' > "$temp/header.tsv"
for table in typed no-before no-after moved; do
  diff -u "$temp/header.tsv" "$temp/$table.tsv"
done
grep -Fxq 'warning: The before snapshot has no indexed JavaScript call sites.' "$temp/typed.err"
grep -Fxq 'warning: The after snapshot has no indexed JavaScript call sites.' "$temp/typed.err"
grep -Fxq 'warning: The before snapshot has no indexed JavaScript call sites.' "$temp/no-before.err"
grep -Fxq 'warning: The after snapshot has no indexed JavaScript call sites.' "$temp/no-after.err"
grep -Fq 'warning: No shared JavaScript call site coordinates.' "$temp/moved.err"

expect_row() {
  local table=$1 decision=$2 site=$3 callee=$4 left=$5 right=$6 expected
  printf -v expected '%s\t%s\t%s\t%s\t%s' "$decision" "$site" "$callee" "$left" "$right"
  if ! grep -Fxq -- "$expected" "$temp/$table.tsv"; then
    printf 'Expected in %s: %s\n' "$table" "$expected" >&2
    cat "$temp/$table.tsv" >&2
    return 1
  fi
}

morning='morning.js:1:8 (render)'
evening='evening.js:1:8 (render)'
expect_row after Retargeted app.js:5:3 render "$morning" "$evening"
expect_row after 'Same target' app.js:6:3 label 'label.js:1:8 (label)' 'label.js:1:8 (label)'
expect_row after Inconclusive app.js:7:3 ping 'zero arguments' 'zero arguments'
expect_row same 'Same target' app.js:5:3 render "$morning" "$morning"
expect_row missing Inconclusive app.js:5:3 render "$morning" unresolved
expect_row ambiguous Inconclusive app.js:5:3 render "$morning" ambiguous
expect_row edited 'Call edited' app.js:5:3 render "$morning" "$evening"

[[ $(grep -c '^Retargeted' "$temp/after.tsv") == 1 ]]
if grep -q '^Retargeted' "$temp"/{same,missing,ambiguous,edited}.tsv; then
  printf 'A negative control reported a retarget.\n' >&2
  exit 1
fi

cat "$temp/after.tsv"
printf 'Verified the import-only comparison and negative controls.\n' >&2

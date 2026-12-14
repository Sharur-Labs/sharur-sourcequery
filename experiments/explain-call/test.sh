#!/bin/sh
set -eu

binary=$1
fixtures=experiments/explain-call/fixtures

expect() {
  if ! printf '%s\n' "$output" | grep -Fx -- "$1" >/dev/null; then
    printf 'Expected line: %s\nActual output:\n%s\n' "$1" "$output" >&2
    exit 1
  fi
}

reject() {
  if output=$("$binary" "$1" "$2" 2>&1); then
    printf 'Expected rejection at %s\n%s\n' "$2" "$output" >&2
    exit 1
  fi
  expect "$3"
}

output=$("$binary" "$fixtures" calls.js:4:31)
expect 'call: calls.js:4:31'
expect 'spelling: choose'
expect 'resolver status: resolved'
expect 'decision stage: function target'
expect 'file import: choose <- label from ./choices.js'
expect 'target: label at choices.js:1:8'
expect 'argument_links[1]: resolved -> value at choices.js:1:23'
if printf '%s\n' "$output" | grep -q '^parse evidence:'; then
  printf 'Unexpected partial-parse evidence for the clean fixture:\n%s\n' "$output" >&2
  exit 1
fi
reject "$fixtures" calls.js:4:30 'error: no indexed call starts at these exact coordinates'

output=$("$binary" "$fixtures" calls.js:8:10)
expect 'spelling: choose'
expect 'resolver status: unsupported'
expect 'decision stage: call support'
expect 'evidence: A caller parameter with the same name shadows the file import.'
expect 'target: no unique indexed function'
expect 'argument_links[1]: unsupported'

output=$("$binary" "$fixtures" missing.js:4:10)
expect 'spelling: choose'
expect 'resolver status: unresolved'
expect 'decision stage: module lookup'
expect 'indexed module path checked: absent.js'
expect 'argument_links[1]: unresolved'

output=$("$binary" "$fixtures" calls.js:12:10)
expect 'spelling: choose'
expect 'resolver status: resolved'
expect 'target: label at choices.js:1:8'
expect 'argument_links: no rows (call has no arguments)'

scratch=$(mktemp -d)
trap 'rm -rf -- "$scratch"' EXIT
cp "$fixtures/choices.js" "$scratch/"
cat > "$scratch/edge.js" <<'JS'
import { label as choose } from "./choices.js";
export function overlapping(value) {
  return choose(value)(value);
}
export function maybeShadowed(value) {
  choose(value);
  { const choose = value; choose(value); }
  choose(value);
}
JS
reject "$scratch" edge.js:3:10 'error: multiple indexed calls share these exact coordinates'
reject "$scratch" edge.js:0:10 'error: line and UTF-8 byte column must be positive integers'

output=$("$binary" "$scratch" edge.js:6:3)
expect 'resolver status: unsupported'
expect 'evidence: The parser marked the call unsupported and recorded a same-name assignment in the caller; precise shadowing at this site is unknown.'
expect 'argument_links[1]: unsupported'

cat > "$scratch/missing-export.js" <<'JS'
import { absent as choose } from "./choices.js";
export function missingExport(value) {
  return choose(value);
}
JS
output=$("$binary" "$scratch" missing-export.js:3:10)
expect 'resolver status: unresolved'
expect 'decision stage: export lookup'
expect 'indexed module path checked: choices.js'
expect 'argument_links[1]: unresolved'

cp "$fixtures/calls.js" "$scratch/"
printf '\nconst unfinished =\n' >> "$scratch/calls.js"
printf '\nconst unfinished =\n' >> "$scratch/choices.js"
output=$("$binary" "$scratch" calls.js:4:31)
expect 'resolver status: resolved'
expect 'parse evidence: caller calls.js contains syntax errors; evidence uses the recovered parse'
expect 'parse evidence: target choices.js contains syntax errors; evidence uses the recovered parse'
expect 'argument_links[1]: resolved -> value at choices.js:1:23'

output=$("$binary" "$scratch" missing-export.js:3:10)
expect 'resolver status: unresolved'
expect 'decision stage: export lookup'
expect 'parse evidence: examined module choices.js contains syntax errors; evidence uses the recovered parse'
expect 'argument_links[1]: unresolved'

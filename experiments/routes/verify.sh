#!/usr/bin/env bash
set -euo pipefail

experiment=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
repository=$(cd -- "$experiment/../.." && pwd)
routes=$repository/build/sourcequery-routes
sourcequery=$repository/build/sourcequery
fixture=$experiment/fixture

expect() {
  local output=$1 evidence=$2
  if [[ $output != *"$evidence"* ]]; then
    printf 'Missing expected evidence %s\n%s\n' "$evidence" "$output" >&2
    exit 1
  fi
}

page=$("$routes" "$fixture" page.py:7:1 canvas.py:1:1 cached.py:10:1)
expect "$page" $'Shortest modeled route\n2 hops'
expect "$page" $'Shortest modeled route avoiding cache  cached.py:10:1\n2 hops'
expect "$page" "fresh.py:5:12  draw -> draw  canvas.py:1:1  [argument 1 = 'sample', 1 linked]"
expect "$page" 'decorate  no positive argument link (ambiguous)'
expect "$page" 'draw  no indexed arguments'
expect "$page" 'draw  no positive argument link (unmapped)'
expect "$page" 'record_preview  no positive argument link (unresolved)'

cached=$("$routes" "$fixture" page.py:7:1 canvas.py:1:1 fresh.py:4:1)
expect "$cached" $'Shortest modeled route avoiding fresh  fresh.py:4:1\n3 hops'
expect "$cached" 'cached.py:6:16  cache -> cache  cached.py:10:1'

comparison=$("$routes" "$fixture" page.py:14:1 canvas.py:1:1 cached.py:10:1)
expect "$comparison" $'Shortest modeled route\n2 hops'
expect "$comparison" $'Shortest modeled route avoiding cache  cached.py:10:1\n3 hops'
expect "$comparison" 'page.py:15:5  cache -> cache  cached.py:10:1'
expect "$comparison" 'cached.py:11:12  draw -> draw  canvas.py:1:1  [argument 1 = person, 2 linked]'
expect "$comparison" 'page.py:16:5  backup -> backup  fresh.py:8:1'

parallel=$("$routes" "$fixture" page.py:19:1 canvas.py:1:1 cached.py:10:1)
expect "$parallel" 'page.py:20:5  fresh -> fresh  fresh.py:4:1'
if grep -Fq 'page.py:20:20  fresh' <<< "$parallel"; then
  printf 'Same-line tie did not choose the earlier call.\n%s\n' "$parallel" >&2
  exit 1
fi

cycle=$("$routes" "$fixture" page.py:23:1 canvas.py:1:1 cached.py:10:1)
expect "$cycle" $'Shortest modeled route\nNo route in the modeled graph.'
expect "$cycle" $'Shortest modeled route avoiding cache  cached.py:10:1\nNo route in the modeled graph.'

trace=$("$sourcequery" "$fixture" -q "TRACE PARAMETER 'person' IN 'page' FILE 'page.py' DEPTH 6")
expect "$trace" 'fresh.py:4 fresh(person) ← argument 1: person [terminal]'
if grep -Fq "argument 1: 'sample'" <<< "$trace"; then
  printf 'The literal argument unexpectedly flowed from person.\n%s\n' "$trace" >&2
  exit 1
fi

long_fixture=$(mktemp -d)
printf -v long_directory '%0127d' 0
cleanup() {
  rm -f -- "$long_fixture/chain.py" "$long_fixture/$long_directory"$'\t'/gallery.py
  if [[ -d $long_fixture/$long_directory$'\t' ]]; then
    rmdir -- "$long_fixture/$long_directory"$'\t'
  fi
  rmdir -- "$long_fixture"
}
trap cleanup EXIT
for (( hop = 0; hop < 33; ++hop )); do
  printf 'def hop%d(person):\n    return hop%d(person)\n\n' "$hop" "$((hop + 1))"
done > "$long_fixture/chain.py"
printf 'def hop33(person):\n    return person\n\ndef outside(person):\n    return person\n' \
  >> "$long_fixture/chain.py"
bounded=$("$routes" "$long_fixture" chain.py:1:1 chain.py:100:1 chain.py:103:1)
expect "$bounded" $'Shortest modeled route\nSearch limit reached before finding a route.'

printf -v long_argument '%0130d' 0
long_path=$long_directory$'\t'/gallery.py
mkdir -- "$long_fixture/$long_directory"$'\t'
printf 'def page():\n    return draw("%s")\n\ndef draw(text):\n    return text\n\ndef cache():\n    pass\n' \
  "$long_argument" > "$long_fixture/$long_path"
full_path=$("$routes" "$long_fixture" "$long_path:1:1" "$long_path:4:1" "$long_path:7:1")
expect "$full_path" "$long_directory\x09/gallery.py:2:12"
expect "$full_path" "$long_directory\x09/gallery.py:4:1"
expect "$full_path" '…'
if [[ $full_path == *"$long_argument"* ]]; then
  printf 'A long argument preview was not capped.\n' >&2
  exit 1
fi

printf 'Route fixtures verified.\n'

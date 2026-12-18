#!/usr/bin/env bash
set -euo pipefail

script_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
fixture=$script_dir/fixture

expect() {
  local pattern=$1 output=$2
  if ! grep -Eq -- "$pattern" <<< "$output"; then
    printf 'Missing expected output matching %s\n%s\n' "$pattern" "$output" >&2
    exit 1
  fi
}

report=$("$script_dir/report.sh" "$fixture" labels.py label)
expect '^definition[[:space:]]+.*labels\.py:1:1[[:space:]]+label$' "$report"
expect '^shape[[:space:]]+2[[:space:]]+1:title[[:space:]]+2:prefix, 3:suffix[[:space:]]+—' "$report"
expect '^shape[[:space:]]+1[[:space:]]+1:title[[:space:]]+—[[:space:]]+2:prefix, 3:suffix' "$report"
expect '^shape[[:space:]]+1[[:space:]]+1:title, 2:prefix, 3:suffix[[:space:]]+—[[:space:]]+—' "$report"
expect '^linked call[[:space:]]+.*browse\.py:5:5[[:space:]]+decorate: 1: title \[to 1:title\]' "$report"
expect '^linked call[[:space:]]+.*browse\.py:8:5[[:space:]]+.*\*extras \[unmapped\]' "$report"
expect '^candidate[[:space:]]+.*browse\.py:9:5[[:space:]]+label: no indexed arguments' "$report"
expect '^candidate[[:space:]]+.*browse\.py:10:5[[:space:]]+label: 1: \*extras \[unmapped\]' "$report"
if grep -Eq 'alternate\.py|browse\.py:11:5' <<< "$report"; then
  printf 'Included a call to another definition or an unconfirmed alias.\n%s\n' "$report" >&2
  exit 1
fi
if [[ $(grep -c '^linked call' <<< "$report") -ne 4 ||
      $(grep -c '^candidate' <<< "$report") -ne 2 ]]; then
  printf 'Unexpected linked call or candidate count.\n%s\n' "$report" >&2
  exit 1
fi

ambiguous=$("$script_dir/report.sh" "$fixture" selection.py caption)
expect '^selection[[:space:]]+.*Multiple definitions match' "$ambiguous"
selected=$("$script_dir/report.sh" "$fixture" selection.py caption 5 1)
expect '^definition[[:space:]]+.*selection\.py:5:1[[:space:]]+caption$' "$selected"
expect '^notice[[:space:]]+0[[:space:]]+.*No confirmed argument links' "$selected"
missing=$("$script_dir/report.sh" "$fixture" selection.py caption 3)
expect '^selection[[:space:]]+.*No matching definition' "$missing"

printf 'Call-shape fixture verified.\n'

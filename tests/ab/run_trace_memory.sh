#!/usr/bin/env bash
set -euo pipefail

if [[ $# -lt 2 || $# -gt 3 ]]; then
  echo "Usage: $0 BEFORE_PROBE AFTER_PROBE [FUNCTION_COUNT]" >&2
  exit 2
fi
before=$(realpath "$1")
after=$(realpath "$2")
functions=${3:-17}
export QT_QPA_PLATFORM=offscreen
sha256sum "$before" "$after"
ulimit -v 3145728

for mode in explorer query; do
  expected=
  for trial in 1 2 3 4; do
    order=(before after)
    if (( trial % 2 == 0 )); then
      order=(after before)
    fi
    for variant in "${order[@]}"; do
      sample=$(timeout --kill-after=5s 135s "${!variant}" "$mode" "$functions")
      printf 'trial=%s variant=%s %s\n' "$trial" "$variant" "$sample"
      hash=${sample##*tree_sha256=}
      if [[ ! $hash =~ ^[0-9a-f]{64}$ || ( -n $expected && $hash != "$expected" ) ]]; then
        echo "Tree digest is missing or differs in $mode" >&2
        exit 1
      fi
      expected=$hash
    done
  done
done

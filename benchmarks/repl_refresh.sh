#!/usr/bin/env bash
set -euo pipefail

if (( $# < 1 || $# > 2 )) || [[ ${2:-baseline} != baseline && ${2:-baseline} != reload ]]; then
  printf 'Usage: %s SOURCEQUERY [baseline|reload]\n' "$0" >&2
  exit 2
fi

binary=$1
mode=${2:-baseline}
fixture=$(mktemp -d)
trap 'rm -rf "$fixture"' EXIT
query='TRACE PARAMETER :item IN :caller FILE :path;'
bindings=('.param item=label' '.param caller=browse' '.param path=card.py')
marker='__sourcequery_benchmark_end__'
marker_query="SELECT '$marker' AS marker;"

write_card() {
  printf 'def browse(label):\n    %s(label)\n' "$1" > "$fixture/card.py"
}

read_callee() {
  local line output='' expected=$1 unexpected=$2
  local expected_word="(^|[^[:alnum:]_])$expected([^[:alnum:]_]|$)"
  local unexpected_word="(^|[^[:alnum:]_])$unexpected([^[:alnum:]_]|$)"
  while IFS= read -r -t 5 -u "$query_out" line; do
    if [[ $line == "$marker" ]]; then
      if [[ ! $output =~ $expected_word || $output =~ $unexpected_word ]]; then
        printf 'Expected trace to show %s alone. Observed:%s\n' "$expected" "$output" >&2
        return 1
      fi
      printf 'Observed callee %s\n' "$expected"
      return 0
    fi
    output+=$'\n'"$line"
  done
  printf 'No complete trace for expected callee %s\n' "$expected" >&2
  return 1
}

write_card prepare
coproc SOURCEQUERY { exec stdbuf -oL "$binary" "$fixture"; }
query_pid=$SOURCEQUERY_PID
exec {query_in}>&"${SOURCEQUERY[1]}" {query_out}<&"${SOURCEQUERY[0]}"

printf '%s\n' "${bindings[@]}" "$query" "$marker_query" >&"$query_in"
read_callee prepare publish
write_card publish
if [[ $mode == reload ]]; then
  printf '.reload\n%s\n' "$query" "$marker_query" >&"$query_in"
  read_callee publish prepare
else
  printf '%s\n' "$query" "$marker_query" >&"$query_in"
  read_callee prepare publish
fi
printf '.quit\n' >&"$query_in"
wait "$query_pid"

if [[ $mode == baseline ]]; then
  if bare=$(printf '%s\n' "$query" | "$binary" "$fixture" 2>&1); then
    printf 'Bare relaunch unexpectedly retained bindings\n' >&2
    exit 1
  fi
  [[ $bare == *'No value supplied for :item.'* ]]
  printf '%s\n' "$bare"
  rebound=$(printf '%s\n' "${bindings[@]}" "$query" | "$binary" "$fixture")
  [[ $rebound == *publish* && $rebound != *prepare* ]]
  printf '%s\n' "$rebound"
fi

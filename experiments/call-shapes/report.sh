#!/usr/bin/env bash
set -euo pipefail

if [[ $# -lt 3 || $# -gt 5 || ( $# -ge 4 && ! $4 =~ ^[1-9][0-9]*$ ) ||
      ( $# -eq 5 && ! $5 =~ ^[1-9][0-9]*$ ) ]]; then
  printf 'Usage: %s INDEX_ROOT DEFINITION_FILE FUNCTION [LINE [COLUMN]]\n' "$0" >&2
  exit 2
fi

script_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
sourcequery=${SOURCEQUERY:-"$script_dir/../../build/sourcequery"}

# Sourcequery decodes JSON-quoted parameter values. Preserve names and paths
# as text even when they contain quotes, whitespace, or scalar-like names.
json_string() {
  local LC_ALL=C value=$1 character index
  printf '"'
  for (( index = 0; index < ${#value}; ++index )); do
    character=${value:index:1}
    case "$character" in
      '"'|\\) printf '\\%s' "$character" ;;
      [[:cntrl:]]) printf '\\u%04x' "'$character" ;;
      *) printf '%s' "$character" ;;
    esac
  done
  printf '"'
}

exec "$sourcequery" \
  --param "definition_file=$(json_string "$2")" \
  --param "definition_name=$(json_string "$3")" \
  --param "definition_line=${4:-null}" \
  --param "definition_column=${5:-null}" \
  --query "$(< "$script_dir/report.sql")" -- "$1"

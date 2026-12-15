#!/bin/sh
set -eu

example_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
repo_dir=$(CDPATH= cd -- "$example_dir/../.." && pwd)
work_dir=$(mktemp -d)
trap 'rm -rf "$work_dir"' EXIT

"${CC:-cc}" -std=c11 -Wall -Wextra -Wformat=2 -Werror \
  "$example_dir/greet.c" -o "$work_dir/input-greeting"
"$work_dir/input-greeting" 'Ada Lovelace' > "$work_dir/greeting"
printf 'Hello, Ada Lovelace!\n' > "$work_dir/expected"
diff -u "$work_dir/expected" "$work_dir/greeting"

status=0
"$work_dir/input-greeting" > "$work_dir/greeting" 2> "$work_dir/usage" || status=$?
test "$status" -eq 2
test ! -s "$work_dir/greeting"
printf 'Usage: input-greeting NAME\n' > "$work_dir/expected"
diff -u "$work_dir/expected" "$work_dir/usage"

"${SOURCEQUERY_BIN:-$repo_dir/build/sourcequery}" "$example_dir" --strict \
  --pack "$example_dir/tour.sql" > "$work_dir/lifecycle"
if ! awk '
  /^== Query 1 / { query = 1 }
  /^== Query 2 / { query = 2 }
  /^== Query 3 / { query = 3 }
  query == 1 && /^0 +NULL +source +0 +assignment +name +greet\.c +9 +15 / { source = 1 }
  query == 1 && /^1 +0 +assignment +1 +assignment +label +greet\.c +10 +15 / { alias = 1 }
  query == 1 && /^2 +1 +argument +2 +argument +label +greet\.c +11 +26 +main +2 +destination +reached/ { reached = 1 }
  query == 2 && /^0 +NULL +source +0 +assignment +name +greet\.c +9 +15 +main +0 +continues +not observed/ { control = 1 }
  query == 3 && /^0 +NULL +source +0 +assignment +value +display\.js +9 +9 +updatePreview / { input = 1 }
  query == 3 && /^1 +0 +argument +1 +argument +value +display\.js +10 +18 +updatePreview / { call = 1 }
  query == 3 && /^2 +1 +parameter +2 +parameter +value +display\.js +4 +25 +setLiteralText +1 +destination +reached/ { helper = 1 }
  END { exit !(source && alias && reached && control && input && call && helper) }
' "$work_dir/lifecycle"; then
  cat "$work_dir/lifecycle" >&2
  exit 1
fi

#!/bin/sh
set -eu

here=$(CDPATH='' cd -P "$(dirname "$0")" && pwd)
binary=${1:-"$here/../../build/sourcequery"}
if [ ! -x "$binary" ]; then
    printf '%s\n' 'Build sourcequery with make or pass the executable path.' >&2
    exit 1
fi
sql=$(cat "$here/siblings.sql")

check() {
    output=$("$binary" "$here/fixture" -q "$sql" \
        --param origin_path=badge.py --param "origin_function=$1")
    rows=$(printf '%s\n' "$output" | awk 'NR > 2 { $1 = $1; print }')
    if [ "$rows" != "$2" ]; then
        printf 'Unexpected rows for %s.\nExpected:\n%s\nActual:\n%s\n' "$1" "$2" "$rows" >&2
        exit 1
    fi
}

# The exact rows include an intentional false positive. The full row check
# excludes reordered calls, two changes, a missing call, and same-language code.
check make_label 'exact javascript badge.js 13 1 buildBadge 2 1,2 0 0
exact javascript badge.js 18 1 clampScore 2 1,2 0 0
near javascript badge.js 23 1 badgeWithOption 3 1,2 1 0
near javascript badge.js 28 1 bannerWithMarker 2 1,3 0 1'
check preview_line 'exact javascript badge.js 51 1 previewText 1 0,1 0 0'
# Same name, path and line, with each method at its own definition column.
check marked_label 'exact javascript badge.js 57 16 greet 1 2,0 0 0
exact javascript badge.js 57 104 greet 1 2,0 0 0'
check caption ''
check normalize_name ''
check blank_space ''
check missing_name ''

printf '%s\n' 'Structural sibling fixture passed (7 queries).'

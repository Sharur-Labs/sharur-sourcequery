#!/bin/sh
set -eu

here=$(CDPATH='' cd -P "$(dirname "$0")" && pwd)
anchor=${1:-"$here/../../build/anchor"}
baseline=${2:-"$here/../../build/sourcequery"}
fixture="$here/fixture"
if [ ! -x "$anchor" ] || [ ! -x "$baseline" ]; then
    printf '%s\n' 'Build the CLI with make and the experiment with experiments/anchor/build.sh.' >&2
    exit 1
fi

check() {
    if [ "$1" != "$2" ]; then
        printf '%s\nExpected:\n%s\nActual:\n%s\n' "$3" "$2" "$1" >&2
        exit 1
    fi
}

contexts() {
    awk -F '\t' -v direction="$1" '$1 == direction {
        print $2 ":" $6 ":" $7, $8, $9, $10, $11 ":" $12 ":" $13
    }'
}

format=$("$anchor" "$fixture" lib.js 1 8)
check "$(printf '%s\n' "$format" | contexts outgoing)" \
    'lib.js:2:10 bracket 1 resolved lib.js:5:1' 'format outgoing sites'
check "$(printf '%s\n' "$format" | contexts incoming)" \
    'compose.js:5:3 makeLabel 1 resolved lib.js:1:8
direct.js:4:10 format 1 resolved lib.js:1:8
lib.js:10:10 format 1 resolved lib.js:1:8' 'format incoming sites'
check "$(printf '%s\n' "$format" | awk -F '\t' '$1 == "partial_file" {print $2}')" \
    'partial.js' 'Partial file evidence'
check "$(printf '%s\n' "$format" | awk -F '\t' '$1 == "coverage" {print $2, $3}')" \
    'indexed_files 6
indexed_calls 12
outgoing_sites 1
incoming_resolved_sites 3
ambiguous 1
resolved 6
unresolved 1
unsupported 4
files_with_parse_errors 1' 'Call resolution coverage'

zero=$("$anchor" "$fixture" lib.js 9 8)
check "$(printf '%s\n' "$zero" | contexts incoming)" \
    'compose.js:14:10 fallback 0 resolved lib.js:9:8' 'Zero-argument alias caller'

outer=$("$anchor" "$fixture" compose.js 3 8)
check "$(printf '%s\n' "$outer" | contexts outgoing)" \
    'compose.js:5:3 makeLabel 1 resolved lib.js:1:8
compose.js:6:10 greet 1 unsupported -:-:-' 'Outer greet'
inner=$("$anchor" "$fixture" compose.js 4 24)
check "$(printf '%s\n' "$inner" | contexts outgoing)" \
    'compose.js:4:55 innerCaption 1 unsupported -:-:-' 'Nested greet'
check "$(printf '%s\n' "$inner" | awk -F '\t' '$1 == "definition" {print $7}')" \
    'unsupported-target' 'Nested definition target eligibility'
if "$anchor" "$fixture" compose.js 4 23 >/dev/null 2>&1; then
    printf '%s\n' 'Accepted a character column instead of the exact UTF-8 byte column.' >&2
    exit 1
fi

overload=$("$anchor" "$fixture" palette.cpp 3 1)
check "$(printf '%s\n' "$overload" | contexts outgoing)" \
    'palette.cpp:3:27 mark 1 ambiguous -:-:-' 'Ambiguous overload call'
mark=$("$anchor" "$fixture" palette.cpp 1 1)
check "$(printf '%s\n' "$mark" | contexts incoming)" '' 'Ambiguous call must stay unattributed'
pending=$("$anchor" "$fixture" compose.js 21 8)
check "$(printf '%s\n' "$pending" | contexts outgoing)" \
    'compose.js:22:10 missingLabel 1 unresolved -:-:-' 'Unresolved call'
partial=$("$anchor" "$fixture" partial.js 1 8)
check "$(printf '%s\n' "$partial" | awk -F '\t' '$1 == "definition" {print $8}')" \
    'parse-errors' 'Selected definition in a partial file'

spelling=$("$baseline" "$fixture" -q "
SELECT files.path, calls.line, calls.column FROM calls
JOIN functions ON functions.id = calls.function_id
JOIN files ON files.id = functions.file_id
WHERE calls.callee = :written
ORDER BY files.path, calls.line, calls.column" --param written=format)
check "$(printf '%s\n' "$spelling" | awk 'NR > 2 {print $1 ":" $2 ":" $3}')" \
    'direct.js:4:10
lib.js:10:10
unrelated.js:6:10' 'A/B exact spelling baseline'

argument_links=$("$baseline" "$fixture" -q "
SELECT COUNT(*) AS links FROM calls
JOIN arguments ON arguments.call_id = calls.id
JOIN argument_links ON argument_links.argument_id = arguments.id
WHERE calls.callee = :written" --param written=fallback)
check "$(printf '%s\n' "$argument_links" | awk 'NR == 3 {print $1}')" \
    '0' 'Argument-link baseline for zero-argument call'

printf '%s\n' 'Anchor fixture passed: exact locations, nesting, alias, zero arguments, uncertainties and A/B baselines.'

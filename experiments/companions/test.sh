#!/usr/bin/env bash
set -euo pipefail

here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
binary=${1:-"$here/../../build/companions"}
temp=$(mktemp -d)
trap 'rm -rf -- "$temp"' EXIT
repo="$temp/test repository"
selected='greeting cards/compose.js'
range=$("$here/fixture.sh" "$repo")
read -r base tip <<< "$range"

report=$("$binary" "$repo" "$selected" "$base" "$tip")
[[ $report == *"Inspected first-parent commits: 5"* ]]
[[ $report == *"Excluded broad commits touching the selected file: 1"*"$tip (6 paths)"* ]]
[[ $report == *"Repeated focused co-edits and current call evidence"$'\n'"  greeting cards/labels.js (2 focused commits)"* ]]
[[ $report == *"outgoing greeting cards/compose.js:5:19 label -> greeting cards/labels.js:1 label"* ]]
[[ $report == *"Repeated focused co-edits without modeled direct calls"$'\n'"  greeting cards/labels.txt (2 focused commits)"* ]]
[[ $report == *"Current call neighbors with no focused co-edits"$'\n'"  greeting cards/frame.js"* ]]
[[ $report == *"outgoing greeting cards/compose.js:6:10 frame -> greeting cards/frame.js:1 frame"* ]]
[[ $(awk '/^    commit / {count++} END {print count}' <<< "$report") == 4 ]]
[[ $report != *"Synthetic Fixture"* ]]
[[ -z $(git -C "$repo" status --porcelain) ]]

if failed=$("$binary" "$repo" "$selected" "$base" "$tip" 4 2 2>&1); then
  printf 'Expected the commit cap to reject the range\n' >&2
  exit 1
fi
[[ $failed == *"commit range exceeds the scan limit"* ]]
if failed=$("$binary" "$repo" "$selected" "$tip" "$base" 2>&1); then
  printf 'Expected a reversed range to fail\n' >&2
  exit 1
fi
[[ $failed == *"BASE must be on TIP's first-parent chain"* ]]

cat > "$repo/greeting cards/preview card.js" <<'EOF'
import { compose } from './compose.js';
export function preview(name) {
  return compose(name);
}
EOF
report=$("$binary" "$repo" "$selected" "$base" "$tip")
[[ $report == *"  greeting cards/preview card.js"$'\n'"    incoming greeting cards/preview card.js:3:10 compose -> greeting cards/compose.js:4 compose"* ]]
[[ $report == *"Inspected first-parent commits: 5"* ]]

other="$temp/second repository"
other_range=$("$here/fixture.sh" "$other")
read -r other_base other_tip <<< "$other_range"
printf 'export function exclusive(name) { return name; }\n' > "$other/greeting cards/only here.js"
expected=$("$binary" "$other" 'greeting cards/only here.js' "$other_base" "$other_tip")
overridden=$(GIT_DIR="$repo/.git" GIT_WORK_TREE="$repo" GIT_COMMON_DIR="$repo/.git" \
  "$binary" "$other" 'greeting cards/only here.js' "$other_base" "$other_tip")
[[ $expected == "$overridden" ]]
printf 'Companions tests passed.\n'

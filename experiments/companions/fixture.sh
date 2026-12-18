#!/usr/bin/env bash
set -euo pipefail

if (( $# != 1 )); then
  printf 'Usage: %s NEW_DIRECTORY\n' "$0" >&2
  exit 2
fi

mkdir -- "$1"
repo=$(cd -- "$1" && pwd)
git -C "$repo" init --quiet --initial-branch=main --object-format=sha1
git_fixture() {
  git -C "$repo" -c user.name='Synthetic Fixture' -c user.email='fixture@example.invalid' \
    -c commit.gpgsign=false -c core.hooksPath=/dev/null -c core.autocrlf=false "$@"
}
commit() {
  GIT_AUTHOR_NAME='Synthetic Fixture' GIT_AUTHOR_EMAIL='fixture@example.invalid' \
    GIT_COMMITTER_NAME='Synthetic Fixture' GIT_COMMITTER_EMAIL='fixture@example.invalid' \
  GIT_AUTHOR_DATE='2001-01-01T00:00:00Z' GIT_COMMITTER_DATE='2001-01-01T00:00:00Z' \
    git_fixture commit --quiet --message "$1"
}

dir='greeting cards'
mkdir -- "$repo/$dir"
cat > "$repo/$dir/compose.js" <<'EOF'
import { label } from './labels.js';
import { frame } from './frame.js';

export function compose(name) {
  const caption = label(name);
  return frame(caption);
}
EOF
cat > "$repo/$dir/labels.js" <<'EOF'
export function label(name) {
  return 'Hello, ' + name;
}
EOF
cat > "$repo/$dir/frame.js" <<'EOF'
export function frame(text) {
  return '[' + text + ']';
}
EOF
printf 'Wording notes.\n' > "$repo/$dir/labels.txt"
printf 'Style guide.\n' > "$repo/$dir/style.txt"
printf 'Card examples.\n' > "$repo/$dir/examples.txt"
printf 'Card readme.\n' > "$repo/$dir/readme.txt"
git_fixture add -- "$dir"
commit 'Create the card examples'
base=$(git_fixture rev-parse HEAD)

for pass in one two; do
  printf '\n// Label revision %s.\n' "$pass" >> "$repo/$dir/compose.js"
  printf '\n// Label revision %s.\n' "$pass" >> "$repo/$dir/labels.js"
  git_fixture add -- "$dir/compose.js" "$dir/labels.js"
  commit "Coordinate labels $pass"
done

for pass in one two; do
  printf '\n// Wording notes revision %s.\n' "$pass" >> "$repo/$dir/compose.js"
  printf 'Wording notes revision %s.\n' "$pass" >> "$repo/$dir/labels.txt"
  git_fixture add -- "$dir/compose.js" "$dir/labels.txt"
  commit "Update wording notes $pass"
done

printf '\n// Style pass.\n' >> "$repo/$dir/compose.js"
printf '\n// Style pass.\n' >> "$repo/$dir/labels.js"
for name in labels style examples readme; do
  printf 'Style pass.\n' >> "$repo/$dir/$name.txt"
done
git_fixture add -- "$dir"
commit 'Apply a six-file style pass'
printf '%s %s\n' "$base" "$(git_fixture rev-parse HEAD)"

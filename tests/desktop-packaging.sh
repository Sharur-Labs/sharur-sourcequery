#!/usr/bin/env bash
set -euo pipefail

repo=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT

expect_failure() {
  if "$@" >"$work/failure" 2>&1; then
    printf 'Expected failure: %s\n' "$*" >&2
    exit 1
  fi
}

make_binary() {
  cat > "$work/binary" <<FIXTURE
#!/usr/bin/env bash
if [[ \$# != 0 && \$1 == --help ]]; then
  [[ \$QT_QPA_PLATFORM == offscreen ]]
  exit
fi
if [[ -n \${SQ_TEST_GUI_LOG:-} ]]; then
  printf '%s\\n' '$1' > "\$SQ_TEST_GUI_LOG"
fi
printf '%s\\n' '$1'
FIXTURE
  chmod +x "$work/binary"
}

make_archive() {
  local version=$1
  make_binary "$version"
  "$repo/utils/package-desktop.sh" "$version" --binary "$work/binary" \
    --deps "$work/deps" --output "$work/archives"
  local name=sourcequery-desktop-v$version-linux-$(uname -m)
  (cd -- "$work/archives" && sha256sum -c "$name.tar.gz.sha256")
  tar -xzf "$work/archives/$name.tar.gz" -C "$work"
  mv -- "$work/$name" "$work/$version"
}

while read -r dependency _; do
  mkdir -p -- "$work/deps/$dependency"
  printf 'Test fixture\n' > "$work/deps/$dependency/LICENSE"
done < "$repo/utils/grammars.lock"
mkdir -p -- "$work/deps/tree-sitter/lib/src/unicode"
printf 'Test fixture\n' > "$work/deps/tree-sitter/lib/src/unicode/LICENSE"

make_archive 0.3.0
make_archive 0.3.1
make_archive 0.3.2
v1=$work/0.3.0
v2=$work/0.3.1
v3=$work/0.3.2
prefix="$work/Desktop Test's files"
command=$prefix/bin/sourcequery-gui
desktop=$prefix/share/applications/sharur-sourcequery.desktop
root=$prefix/libexec/sharur-sourcequery-desktop
mkdir -p -- "$prefix/bin" "$prefix/libexec/sharur-sourcequery"
printf 'cli fixture\n' > "$prefix/libexec/sharur-sourcequery/sourcequery"
ln -s ../libexec/sharur-sourcequery/sourcequery "$prefix/bin/sq"

expect_failure "$v1/install.py" rollback 0.3.0 --prefix "$work/missing"
printf 'other command\n' > "$command"
expect_failure "$v1/install.py" install --prefix "$prefix"
grep -F 'unrelated file' "$work/failure"
[[ $(cat -- "$command") == 'other command' ]]
rm -- "$command"

"$v1/install.py" install --prefix "$prefix"
[[ $("$command" fixture) == 0.3.0 ]]
[[ -f $desktop ]]
if command -v desktop-file-validate >/dev/null; then
  desktop-file-validate "$desktop"
fi
if command -v gio >/dev/null; then
  SQ_TEST_GUI_LOG="$work/launched" gio launch "$desktop"
  for attempt in {1..20}; do
    [[ -s $work/launched ]] && break
    sleep 0.05
  done
  [[ $(cat -- "$work/launched") == 0.3.0 ]]
fi
"$v1/install.py" install --prefix "$prefix"
"$v2/install.py" upgrade --prefix "$prefix"
[[ $("$command" fixture) == 0.3.1 ]]
"$v1/install.py" status --prefix "$prefix" | grep -F 'Active desktop release: 0.3.1'
"$v2/install.py" rollback 0.3.0 --prefix "$prefix"
[[ $("$command" fixture) == 0.3.0 ]]
expect_failure "$v2/install.py" rollback 0.9.0 --prefix "$prefix"
[[ $("$command" fixture) == 0.3.0 ]]

printf 'wrong-architecture\n' > "$v2/ARCH"
expect_failure "$v2/install.py" upgrade --prefix "$prefix"
grep -F 'this host is' "$work/failure"
printf '%s\n' "$(uname -m)" > "$v2/ARCH"
printf '# altered\n' >> "$v2/sourcequery-gui"
expect_failure "$v2/install.py" upgrade --prefix "$prefix"
grep -F 'Checksum mismatch' "$work/failure"
printf '#!/bin/sh\necho missing-qt >&2\nexit 1\n' > "$v3/sourcequery-gui"
(
  cd -- "$v3"
  sha256sum sourcequery-gui sharur-sourcequery.desktop.in > SHA256SUMS
)
expect_failure "$v3/install.py" upgrade --prefix "$prefix"
grep -F 'missing-qt' "$work/failure"
[[ $("$command" fixture) == 0.3.0 ]]
[[ ! -e $root/releases/0.3.2 ]]

# The desktop command runs independently after moving its source archive.
mv -- "$v1" "$work/moved"
[[ $("$command" fixture) == 0.3.0 ]]
rm -- "$desktop"
printf 'other launcher\n' > "$desktop"
printf 'preserve\n' > "$root/releases/0.3.1/user.txt"
expect_failure "$v2/install.py" uninstall --prefix "$prefix"
[[ ! -e $command && ! -L $command ]]
[[ $(cat -- "$desktop") == 'other launcher' ]]
[[ $(cat -- "$root/releases/0.3.1/user.txt") == preserve ]]
[[ ! -e $root/releases/0.3.0 ]]
rm -- "$root/releases/0.3.1/user.txt"
"$v2/install.py" uninstall --prefix "$prefix"
[[ ! -e $root ]]
[[ $(cat -- "$prefix/bin/sq") == 'cli fixture' ]]
"$v2/install.py" uninstall --prefix "$prefix"

HOME="$work/test-home" "$work/moved/install.py" install
[[ $("$work/test-home/.local/bin/sourcequery-gui" fixture) == 0.3.0 ]]
HOME="$work/test-home" "$work/moved/install.py" uninstall

#!/usr/bin/env bash
set -euo pipefail

usage() {
  cat <<'USAGE'
Usage: utils/package-desktop.sh VERSION [--binary FILE] [--deps DIR] [--output DIR]

Package an existing Linux desktop build. Defaults are build/sourcequery-gui,
build/deps for Tree-sitter licenses, and build/ for the resulting archive.
USAGE
}

fail() {
  printf '%s\n' "$*" >&2
  exit 1
}

if [[ ${1:-} == --help || $# == 0 ]]; then
  usage
  exit 0
fi
repo=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
version=$1
shift
[[ $version =~ ^[0-9][0-9A-Za-z.+-]{0,63}$ && $version != *. ]] || fail "Invalid version: $version"
[[ $(uname -s) == Linux ]] || fail "The desktop archive targets Linux."
binary=$repo/build/sourcequery-gui
deps=$repo/build/deps
output=$repo/build
while (( $# )); do
  (( $# >= 2 )) || fail "$1 requires a path."
  case $1 in
    --binary) binary=$2 ;;
    --deps) deps=$2 ;;
    --output) output=$2 ;;
    *) fail "Unknown option $1." ;;
  esac
  shift 2
done
[[ -f $binary && -x $binary ]] || fail "Missing executable $binary. Build the desktop with make gui."
binary=$(realpath -- "$binary")
mkdir -p -- "$output"
output=$(realpath -- "$output")
name="sourcequery-desktop-v$version-linux-$(uname -m)"
stage=$(mktemp -d "$output/.desktop-package.XXXXXXXX")
trap 'rm -rf -- "$stage"' EXIT
package=$stage/$name
mkdir -p -- "$package/licenses"
install -m 755 -- "$binary" "$package/sourcequery-gui"
install -m 755 -- "$repo/gui/packaging/install.py" "$package/install.py"
install -m 644 -- "$repo/gui/packaging/sharur-sourcequery.desktop" "$package/sharur-sourcequery.desktop.in"
install -m 644 -- "$repo/docs/desktop-install.md" "$package/README.md"
install -m 644 -- "$repo"/gui/fonts/OFL-*.txt "$package/licenses/"
while read -r dependency tag _; do
  install -m 644 -- "$deps/$dependency/LICENSE" "$package/licenses/$dependency-$tag.txt"
done < "$repo/utils/grammars.lock"
install -m 644 -- "$deps/tree-sitter/lib/src/unicode/LICENSE" "$package/licenses/unicode.txt"
printf '%s\n' "$version" > "$package/VERSION"
printf '%s\n' "$(uname -m)" > "$package/ARCH"
(
  cd -- "$package"
  sha256sum sourcequery-gui sharur-sourcequery.desktop.in > SHA256SUMS
  ./install.py check
)
tar --owner=0 --group=0 -C "$stage" -czf "$stage/$name.tar.gz" "$name"
(
  cd -- "$stage"
  sha256sum "$name.tar.gz" > "$name.tar.gz.sha256"
)
mv -- "$stage/$name.tar.gz" "$stage/$name.tar.gz.sha256" "$output/"
cat -- "$output/$name.tar.gz.sha256"

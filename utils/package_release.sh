#!/usr/bin/env bash
# Package the already tested Linux binary with examples and upstream notices.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
if [[ $(uname -s) != Linux ]]; then
  echo 'This binary package targets Linux.' >&2
  exit 1
fi

if ! git diff --quiet HEAD --; then
  echo 'Commit or set aside tracked changes before packaging a release.' >&2
  exit 1
fi

make build/sourcequery
version=$(build/sourcequery --version)
[[ $version =~ ^sourcequery\ ([0-9]+[.][0-9]+([.][0-9]+)?)$ ]]
name="sourcequery-v${BASH_REMATCH[1]}-linux-$(uname -m)"
stage=$(mktemp -d build/.package.XXXXXXXX)
trap 'rm -rf -- "$stage"' EXIT
package="$stage/$name"
mkdir -p "$package/build" "$package/licenses"
install -m 755 build/sourcequery "$package/build/sourcequery"
# Only ship tracked docs and fixtures, including hidden files when present.
git archive HEAD -- README.md docs examples | tar -xf - -C "$package"
while read -r dependency tag _; do
  cp "build/deps/$dependency/LICENSE" "$package/licenses/$dependency-$tag.txt"
done < utils/grammars.lock
cp build/deps/tree-sitter/lib/src/unicode/LICENSE "$package/licenses/unicode.txt"
cp utils/grammars.lock "$package/licenses/"
(
  cd "$package"
  build/sourcequery examples/forwarding < examples/forwarding/tour.sql | grep -F 'frame.js' >/dev/null
)
chmod -R a+rX "$package"
tar --owner=0 --group=0 -C "$stage" -czf "build/$name.tar.gz" "$name"
cd build
sha256sum "$name.tar.gz" | tee "$name.tar.gz.sha256"

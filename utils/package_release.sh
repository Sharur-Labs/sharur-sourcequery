#!/usr/bin/env bash
# Build an isolated copy of HEAD, independent of local sources and stale objects.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
if [[ $(uname -s) != Linux ]]; then
  echo 'This binary package targets Linux.' >&2
  exit 1
fi
revision=$(git rev-parse --verify HEAD)
if ! git diff --quiet "$revision" --; then
  echo 'Commit or set aside tracked changes before packaging a release.' >&2
  exit 1
fi

mkdir -p build
stage=$(mktemp -d "$PWD/build/.package.XXXXXXXX")
trap 'rm -rf -- "$stage"' EXIT
source_dir="$stage/source"
mkdir "$source_dir"
git archive "$revision" | tar -xf - -C "$source_dir"
make -C "$source_dir" -j"${JOBS:-4}" build/sourcequery
binary="$source_dir/build/sourcequery"
version=$("$binary" --version)
[[ $version =~ ^sourcequery\ ([0-9]+[.][0-9]+([.][0-9]+)?)$ ]]
name="sourcequery-v${BASH_REMATCH[1]}-linux-$(uname -m)"
package="$stage/$name"
mkdir -p "$package/build" "$package/licenses"
install -m 755 "$binary" "$package/build/sourcequery"
install -m 755 "$source_dir/install.sh" "$package/install.sh"
cp -R "$source_dir"/{README.md,docs,examples} "$package/"
printf '%s\n' "$revision" > "$package/REVISION"
while read -r dependency tag _; do
  cp "$source_dir/build/deps/$dependency/LICENSE" "$package/licenses/$dependency-$tag.txt"
done < "$source_dir/utils/grammars.lock"
cp "$source_dir/build/deps/tree-sitter/lib/src/unicode/LICENSE" "$package/licenses/unicode.txt"
cp "$source_dir/utils/grammars.lock" "$package/licenses/"
(
  install_root="$stage/installed"
  "$package/install.sh" --destdir "$install_root"
  export PATH="$install_root/usr/local/bin:$PATH"
  [[ $(sq --version) == "$version" ]]
  sq "$package/examples/forwarding" < "$package/examples/forwarding/tour.sql" | grep -F 'frame.js' >/dev/null
)
chmod -R a+rX "$package"
tar --owner=0 --group=0 -C "$stage" -czf "$stage/$name.tar.gz" "$name"
mv "$stage/$name.tar.gz" build/
cd build
sha256sum "$name.tar.gz" | tee "$name.tar.gz.sha256"

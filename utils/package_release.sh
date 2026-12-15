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
make -C "$source_dir" -j"${JOBS:-4}" build/portable/sourcequery
binary="$source_dir/build/portable/sourcequery"

# A successful smoke test on the build machine can mask missing dependencies.
# Fail closed if an application library leaks into the runtime requirements.
dynamic=$(LC_ALL=C readelf -dW "$binary")
while read -r entry; do
  [[ $entry == *"(NEEDED)"* ]] || continue
  case "$entry" in
    *"[libc.so.6]"|*"[libm.so.6]"|*"[ld-linux"*.so.*"]") ;;
    *) echo "Unexpected shared dependency in release: $entry" >&2; exit 1 ;;
  esac
done <<< "$dynamic"
glibc=$(LC_ALL=C readelf --version-info -W "$binary" |
  sed -n 's/.*Name: GLIBC_\([0-9.]*\) .*/\1/p' | sort -V | tail -n 1)
[[ -n $glibc ]] || { echo "Cannot determine the required glibc version." >&2; exit 1; }
version=$("$binary" --version)
[[ $version =~ ^sourcequery\ ([0-9]+[.][0-9]+([.][0-9]+)?)$ ]]
name="sourcequery-v${BASH_REMATCH[1]}-linux-$(uname -m)"
package="$stage/$name"
mkdir -p "$package/build" "$package/licenses"
install -m 755 "$binary" "$package/build/sourcequery"
install -m 755 "$source_dir/install.sh" "$package/install.sh"
cp -R "$source_dir"/{README.md,docs,examples} "$package/"
printf '%s\n' "$revision" > "$package/REVISION"
printf '%s\n' "$glibc" > "$package/GLIBC_MINIMUM"
while read -r dependency tag _; do
  cp "$source_dir/build/deps/$dependency/LICENSE" "$package/licenses/$dependency-$tag.txt"
done < "$source_dir/utils/grammars.lock"
cp "$source_dir/build/deps/tree-sitter/lib/src/unicode/LICENSE" "$package/licenses/unicode.txt"
cp "$source_dir/utils/grammars.lock" "$package/licenses/"
# Include the distro notices for the linked libraries and GCC runtime exception.
for dependency in libsqlite3-0 libedit2 libtinfo6 libbsd0 libmd0 libstdc++6 libgcc-s1; do
  cp "/usr/share/doc/$dependency/copyright" "$package/licenses/$dependency.txt"
done
cp /usr/share/common-licenses/GPL-3 "$package/licenses/GPL-3.txt"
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

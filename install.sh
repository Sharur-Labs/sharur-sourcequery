#!/usr/bin/env bash
set -euo pipefail

usage() {
  cat <<'EOF'
Usage: ./install.sh [--user | --prefix DIR] [--destdir DIR]

Install Sourcequery as sq under /usr/local by default.
  --user          Install under $HOME/.local.
  --prefix DIR    Install under an absolute prefix.
  --destdir DIR   Stage the installation under an absolute root directory.
  --help          Show this help.
EOF
}

fail() {
  printf '%s\n' "$*" >&2
  exit 1
}

prefix=/usr/local
destdir=
while (( $# )); do
  case "$1" in
    --help) usage; exit 0 ;;
    --user) prefix="${HOME:?Set HOME to use --user}/.local"; shift ;;
    --prefix|--destdir)
      (( $# >= 2 )) || fail "$1 requires a directory."
      if [[ $1 == --prefix ]]; then
        prefix=$2
      else
        destdir=$2
      fi
      shift 2
      ;;
    *) fail "Unknown option $1. See ./install.sh --help." ;;
  esac
done
[[ $prefix == /* ]] || fail 'The install prefix must be an absolute path.'
[[ -z $destdir || $destdir == /* ]] || fail 'The staging directory must be an absolute path.'

source_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" >/dev/null && pwd)
binary=${SOURCEQUERY_INSTALL_BINARY:-"$source_dir/build/sourcequery"}
[[ -x $binary ]] || fail "Missing executable $binary. Run make in the source checkout first."

prefix=${prefix%/}
install_root="${destdir%/}$prefix"
bindir="$install_root/bin"
libexecdir="$install_root/libexec/sharur-sourcequery"
command_path="$bindir/sq"
command_link=../libexec/sharur-sourcequery/sourcequery

installed_link() {
  [[ -L $command_path && $(readlink -- "$command_path") == "$command_link" ]]
}

if [[ -e $command_path || -L $command_path ]] && ! installed_link; then
  fail "An unrelated command already exists at $command_path. Choose another prefix."
fi

umask 022
mkdir -p -- "$bindir" "$libexecdir"
temp=$(mktemp -- "$libexecdir/.sourcequery.XXXXXXXX")
trap 'rm -f -- "$temp"' EXIT
install -m 755 -- "$binary" "$temp"
# Test the staged executable on this host before replacing a working install.
# Keep the loader's diagnostic visible (missing library, incompatible ABI, etc.).
if ! "$temp" --version >/dev/null; then
  fail "Cannot run the new sq on this host. Check the architecture and glibc version. No existing command was replaced."
fi
mv -fT -- "$temp" "$libexecdir/sourcequery"

if ! installed_link; then
  # The destination may have changed since the collision check. Never replace it.
  ln -sT -- "$command_link" "$command_path" || installed_link || exit 1
fi

printf 'Installed %s\n' "$command_path"
if [[ -z $destdir && ! $(command -v sq) -ef $command_path ]]; then
  printf 'Put %s early in PATH to run Sourcequery as sq.\n' "$bindir" >&2
fi

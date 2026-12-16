#!/usr/bin/env bash
# Feed the release archive on stdin inside a clean Linux container.
set -euo pipefail
work=$(mktemp -d)
cd "$work"
tar -xzf -
cd sourcequery-v*-linux-*
./install.sh
version=$(sq --version)
[[ $version == "sourcequery "* ]]
sq examples/forwarding < examples/forwarding/tour.sql | grep -F frame.js >/dev/null
sq examples/forwarding -q "TRACE PARAMETER 'person' IN 'addSalutation'" |
  grep -F 'from greet argument 1: recipient at compose.js:5:26' >/dev/null
sq examples/agenda -q "TRACE PARAMETER 'title' IN 'buildCard'" --strict --status-json |
  grep -F '"rule":"caption-sequence"' >/dev/null
sq examples/lifecycle --pack examples/lifecycle/tour.sql --strict --status-json |
  grep -F '"rule":"caption-return"' >/dev/null

# A failed upgrade must leave both the link and the working executable intact.
if SOURCEQUERY_INSTALL_BINARY=/bin/false ./install.sh > /dev/null 2>failure.log; then
  echo 'Installer accepted an executable that failed to start.' >&2
  exit 1
fi
grep -F 'No existing command was replaced' failure.log
[[ $(sq --version) == "$version" ]]

# The installed commands must be independent of the unpacked archive.
./install.sh --user
mv build/sourcequery build/moved
cd /
[[ $("$HOME/.local/bin/sq" --version) == "$version" ]]
[[ $(sq --version) == "$version" ]]

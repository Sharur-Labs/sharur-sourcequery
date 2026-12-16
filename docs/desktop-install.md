# Install Sourcequery Desktop on Linux

The desktop archive is distributed separately from the [Sourcequery command
line](install.md). It installs `sourcequery-gui` and a **Sharur Sourcequery**
application menu entry. Each desktop release contains its native query engine.

## Requirements

Use a Linux build for your machine architecture and distribution or a compatible
distribution. The executable uses shared libraries from the host, including
glibc, the C++ runtime, SQLite, and Qt 6 Widgets. Installation uses Python 3.9
or later and verifies that the application can load those libraries and start
with Qt's offscreen platform plugin. Use a graphical desktop session with Qt's
XCB or Wayland platform plugin to open the application.

On Debian or Ubuntu, install the Qt 6 runtime, base platform plugins, and SQLite.
Package names can vary by distribution release.

```sh
sudo apt install python3 libqt6widgets6 qt6-qpa-plugins libsqlite3-0
# For a native Wayland session, also install qt6-wayland.
```

Builds made on a newer distribution may require newer versions of those
libraries than an older distribution supplies. A failed runtime check includes
the loader or Qt error.

## Install and launch

Replace the archive name with the one for your release and architecture. Keep
the checksum file next to the archive. Use the checksum provided through the
same trusted release channel.

```sh
sha256sum -c sourcequery-desktop-v0.3.0-linux-x86_64.tar.gz.sha256
tar -xzf sourcequery-desktop-v0.3.0-linux-x86_64.tar.gz
cd sourcequery-desktop-v0.3.0-linux-x86_64
./install.py check
./install.py install
"$HOME/.local/bin/sourcequery-gui" /path/to/source
```

The default prefix is `$HOME/.local`. Use `--prefix /absolute/path` on every
management command to use a different prefix. Application menus discover the
entry under the prefix's `share/applications` directory when that directory is
in the session's XDG data search path. The per-user default works with standard
XDG settings. If your shell includes the prefix's `bin` directory in PATH,
you can run `sourcequery-gui` directly.

## Upgrade, roll back, and uninstall

Extract a newer release and run its installer. Activation switches the command
and menu entry together after the executable passes its runtime check. Older
releases stay installed until removal.

```sh
./install.py upgrade
./install.py status
./install.py rollback 0.3.0
./install.py uninstall
```

Use the version shown by `status` when rolling back. Any desktop archive's
installer can manage the releases under the same prefix, so the extracted
archive can be removed and re-extracted when needed. Uninstall removes the
desktop launchers and recognized releases. It preserves application settings,
repository indexes, existing CLI files, and unrecognized or modified files
under the installation prefix.

## Build an archive

Install the [CLI build prerequisites](../README.md#quickstart) plus `pkg-config`,
`qt6-base-dev`, and `qt6-base-dev-tools` on Debian or Ubuntu. Build on the oldest
distribution you intend to support, then check the archive on each target
distribution.

```sh
make -j4 gui
utils/package-desktop.sh 0.3.0
tests/desktop-packaging.sh
```

The packager uses `build/sourcequery-gui` and the licenses fetched by the build.
It verifies the staged program and writes the archive and its SHA-256 checksum
to `build/`. Pass `--binary FILE`, `--deps DIR`, or `--output DIR` to use other
paths. The desktop installer and packager run independently of the CLI
installer and package.

# Install Sourcequery Desktop on Linux

Sourcequery Desktop 0.4.0 ships alongside the v0.4 CLI as a separate
Linux archive. It installs `sourcequery-gui` and a **Sharur Sourcequery**
application menu entry. Each desktop release contains its native query engine.

## Requirements

The Linux x86-64 build uses shared libraries from the host. It requires
Qt 6 Widgets (6.8 or later in the Qt 6 series), SQLite 3, glibc 2.35 or
later, and a C++ runtime providing `GLIBCXX_3.4.32`. The Python 3.9+ installer
checks that the application can start with Qt's offscreen platform plugin.
Use a graphical session with Qt's XCB or Wayland plugin to open the application.

On Debian 13, the Qt GUI package includes the base platform plugins.
Install the runtime dependencies with the following command.

```sh
sudo apt install python3 libqt6widgets6 libqt6gui6 libsqlite3-0
# For a native Wayland session, also install qt6-wayland.
```

Builds made on a newer distribution may require newer versions of those
libraries than an older distribution supplies. A failed runtime check includes
the loader or Qt error.

## Install and launch

Download the desktop archive and the release’s `checksums.txt` into the same
directory. Verify the desktop entry before unpacking the archive.

```sh
grep -F '  sourcequery-desktop-v0.4.0-linux-x86_64.tar.gz' checksums.txt | sha256sum -c -
tar -xzf sourcequery-desktop-v0.4.0-linux-x86_64.tar.gz
cd sourcequery-desktop-v0.4.0-linux-x86_64
./install.py check
./install.py install
"$HOME/.local/bin/sourcequery-gui" /path/to/source
```

If you downloaded the individual checksum instead, verify the archive with
`sha256sum -c sourcequery-desktop-v0.4.0-linux-x86_64.tar.gz.sha256` before unpacking.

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

From a source checkout, install the CLI build prerequisites listed in
`docs/install.md` plus `pkg-config`, `qt6-base-dev` and `qt6-base-dev-tools` on
Debian or Ubuntu. Build on the oldest
distribution you intend to support, then check the archive on each target
distribution.

```sh
make -j4 gui
utils/package-desktop.sh 0.4.0
tests/desktop-packaging.sh
```

The packager uses `build/sourcequery-gui` and the licenses fetched by the build.
It verifies the staged program and writes the archive and its SHA-256 checksum
to `build/`. Pass `--binary FILE`, `--deps DIR`, or `--output DIR` to use other
paths. The desktop installer and packager run independently of the CLI
installer and package.

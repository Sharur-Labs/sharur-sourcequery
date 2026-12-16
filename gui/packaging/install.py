#!/usr/bin/env python3
"""Install or manage a Sourcequery desktop archive under a Linux prefix."""

import argparse
from contextlib import contextmanager
import fcntl
import hashlib
import os
from pathlib import Path
import platform
import re
import shutil
import subprocess
import sys
import tempfile


APP = "sharur-sourcequery-desktop"
BINARY = "sourcequery-gui"
DESKTOP = "sharur-sourcequery.desktop"
SUMS = "SHA256SUMS"
MARKER = b"Sourcequery desktop installation v1\n"
VERSION_RE = re.compile(r"[0-9][0-9A-Za-z.+-]{0,63}")


def version_id(text):
    if not VERSION_RE.fullmatch(text) or text.endswith("."):
        raise ValueError(f"Invalid release version {text!r}")
    return text


def exists(path):
    return path.exists() or path.is_symlink()


def regular(path):
    if path.is_symlink() or not path.is_file():
        raise ValueError(f"Expected a regular file at {path}")
    return path


def directory(path, create=False):
    if create:
        path.mkdir(exist_ok=True)
    if path.is_symlink() or not path.is_dir():
        raise ValueError(f"Expected a directory at {path}")
    return path


def digest(path):
    with regular(path).open("rb") as stream:
        sha = hashlib.sha256()
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            sha.update(block)
    return sha.hexdigest()


def checksums(path, names):
    return "".join(f"{digest(path / name)}  {name}\n" for name in names)


def verify(path, names):
    if regular(path / SUMS).read_text(encoding="ascii") != checksums(path, names):
        raise ValueError(f"Checksum mismatch in {path}")


def probe(binary):
    if not os.access(binary, os.X_OK):
        raise ValueError(f"Missing executable permission on {binary}")
    try:
        result = subprocess.run(
            [str(binary), "--help"],
            env={**os.environ, "QT_QPA_PLATFORM": "offscreen"},
            capture_output=True,
            text=True,
            errors="replace",
            timeout=15,
            cwd=binary.parent,
        )
    except subprocess.TimeoutExpired as error:
        raise ValueError(f"Desktop runtime check timed out for {binary}") from error
    if result.returncode != 0:
        detail = result.stderr.strip() or result.stdout.strip()
        raise ValueError(f"Desktop runtime check failed for {binary} ({result.returncode})\n{detail}")


def check_package(package):
    version = version_id(regular(package / "VERSION").read_text(encoding="ascii").strip())
    arch = regular(package / "ARCH").read_text(encoding="ascii").strip()
    if arch != platform.machine():
        raise ValueError(f"This archive targets {arch}; this host is {platform.machine()}")
    verify(package, (BINARY, f"{DESKTOP}.in"))
    return version


def desktop_entry(template, command):
    path = str(command)
    if any(ord(char) < 32 or ord(char) == 127 for char in path):
        raise ValueError("The command path contains a control character")
    # Exec's quoting is parsed after Desktop Entry value escaping.
    quoted = path.translate(str.maketrans({"%": "%%", "\\": "\\\\", '"': '\\"',
                                           "`": "\\`", "$": "\\$"}))
    values = {"@EXEC@": f'"{quoted}"'.replace("\\", "\\\\"),
              "@TRY_EXEC@": path.replace("\\", "\\\\")}
    return re.sub(r"@EXEC@|@TRY_EXEC@", lambda match: values[match[0]], template)


@contextmanager
def lock_directory(path):
    descriptor = os.open(path, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW)
    try:
        fcntl.flock(descriptor, fcntl.LOCK_EX)
        yield
    finally:
        os.close(descriptor)


def is_link(path, target):
    return path.is_symlink() and os.readlink(path) == target


class Installation:
    def __init__(self, prefix):
        self.prefix = prefix
        self.libexec = prefix / "libexec"
        self.root = self.libexec / APP
        self.releases = self.root / "releases"
        self.marker = self.root / ".installation"
        self.active = self.root / "current"
        self.command = prefix / "bin" / BINARY
        self.launcher = prefix / "share" / "applications" / DESKTOP
        self.links = {
            self.command: f"../libexec/{APP}/current/{BINARY}",
            self.launcher: f"../../libexec/{APP}/current/{DESKTOP}",
        }

    def state(self, create=False):
        if not exists(self.root):
            if not create:
                return False
            self.root.mkdir()
            self.marker.write_bytes(MARKER)
        directory(self.root)
        if regular(self.marker).read_bytes() != MARKER:
            raise ValueError(f"Unrecognized installation at {self.root}")
        directory(self.releases, create=create)
        return True

    def current(self):
        if not exists(self.active):
            return None
        if not self.active.is_symlink():
            raise ValueError(f"Unrecognized active release at {self.active}")
        target = os.readlink(self.active)
        if not target.startswith("releases/"):
            raise ValueError(f"Unrecognized active release at {self.active}")
        return version_id(target.removeprefix("releases/"))

    def check_links(self, create=False):
        for link, target in self.links.items():
            parent = link.parent
            if link == self.launcher and (create or exists(parent.parent)):
                directory(parent.parent, create=create)
            if create or exists(parent):
                directory(parent, create=create)
            if exists(link) and not is_link(link, target):
                raise ValueError(f"An unrelated file already exists at {link}")

    def install(self, package, version):
        self.check_links(create=True)
        self.state(create=True)
        self.current()
        release = self.releases / version
        template = regular(package / f"{DESKTOP}.in").read_text(encoding="utf-8")
        entry = desktop_entry(template, self.command)
        if exists(release):
            directory(release)
            verify(release, (BINARY, DESKTOP))
            if (digest(release / BINARY) != digest(package / BINARY)
                    or (release / DESKTOP).read_text(encoding="utf-8") != entry):
                raise ValueError(f"Version {version} already exists with different contents")
        else:
            # Stage the verified binary before publishing the release directory.
            with tempfile.TemporaryDirectory(dir=self.root) as staging:
                staged = Path(staging) / version
                staged.mkdir()
                shutil.copy2(package / BINARY, staged / BINARY)
                (staged / DESKTOP).write_text(entry, encoding="utf-8")
                (staged / SUMS).write_text(checksums(staged, (BINARY, DESKTOP)), encoding="ascii")
                probe(staged / BINARY)
                staged.rename(release)
        self.activate(version)

    def activate(self, version):
        self.current()
        release = directory(self.releases / version)
        verify(release, (BINARY, DESKTOP))
        probe(release / BINARY)
        self.check_links(create=True)
        created = []
        try:
            for link, target in self.links.items():
                if not exists(link):
                    link.symlink_to(target)
                    created.append((link, target))
            # Every public launcher follows the same atomic active-release pointer.
            with tempfile.TemporaryDirectory(dir=self.root) as staging:
                pointer = Path(staging) / "current"
                pointer.symlink_to(f"releases/{version}")
                pointer.replace(self.active)
        except OSError:
            for link, target in created:
                if is_link(link, target):
                    link.unlink()
            raise
        print(f"Active desktop release {version} at {self.command}")

    def status(self):
        current = self.current()
        print(f"Active desktop release: {current or 'none'}")
        print("Installed desktop releases:")
        for release in sorted(self.releases.iterdir()):
            if VERSION_RE.fullmatch(release.name) and release.is_dir() and not release.is_symlink():
                print(f"  {release.name}")

    def uninstall(self):
        # Check shared directories before touching paths inside them.
        for path in (self.command.parent, self.launcher.parent.parent, self.launcher.parent):
            if exists(path):
                directory(path)
        current = self.current()
        for link, target in self.links.items():
            if is_link(link, target):
                link.unlink()
        if current:
            self.active.unlink()
        retained = []
        for release in self.releases.iterdir():
            try:
                version_id(release.name)
                directory(release)
                if {path.name for path in release.iterdir()} != {BINARY, DESKTOP, SUMS}:
                    raise ValueError(f"Unexpected files in {release}")
                verify(release, (BINARY, DESKTOP))
            except (OSError, UnicodeError, ValueError) as error:
                retained.append(str(error))
                continue
            for name in (BINARY, DESKTOP, SUMS):
                (release / name).unlink()
            release.rmdir()
        retained.extend(f"Unexpected path {path}" for path in self.root.iterdir()
                        if path not in {self.marker, self.releases})
        if retained:
            raise ValueError("Preserved unrecognized desktop files:\n" + "\n".join(retained))
        self.releases.rmdir()
        self.marker.unlink()
        self.root.rmdir()
        print("Removed the Sourcequery desktop installation")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="action", required=True)
    commands.add_parser("check", help="Check the archive and the local desktop runtime")
    for action in ("install", "upgrade", "rollback", "status", "uninstall"):
        command = commands.add_parser(action)
        command.add_argument("--prefix", type=Path, default=Path.home() / ".local")
        if action == "rollback":
            command.add_argument("version")
    args = parser.parse_args()
    if platform.system() != "Linux":
        raise ValueError("The desktop archive targets Linux")
    package = Path(__file__).resolve().parent
    if args.action in ("check", "install", "upgrade"):
        version = check_package(package)
        if args.action == "check":
            probe(package / BINARY)
            print(f"Desktop release {version} passed the runtime check")
            return
    if not args.prefix.is_absolute():
        raise ValueError("The installation prefix must be an absolute path")
    prefix = args.prefix.resolve()
    installation = Installation(prefix)
    installing = args.action in ("install", "upgrade")
    if installing:
        prefix.mkdir(parents=True, exist_ok=True)
        directory(installation.libexec, create=True)
    elif not exists(installation.libexec):
        if args.action == "rollback":
            raise ValueError("No Sourcequery desktop installation found")
        print("No Sourcequery desktop installation found")
        return
    directory(installation.libexec)
    with lock_directory(installation.libexec):
        if installing:
            installation.install(package, version)
        elif not installation.state():
            if args.action == "rollback":
                raise ValueError("No Sourcequery desktop installation found")
            print("No Sourcequery desktop installation found")
        elif args.action == "rollback":
            installation.activate(version_id(args.version))
        elif args.action == "status":
            installation.status()
        else:
            installation.uninstall()


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError) as error:
        sys.exit(str(error))

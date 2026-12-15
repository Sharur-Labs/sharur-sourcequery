"""Build the wheel's extension with the same native sources used by make."""

import shlex
import subprocess
import sys
import sysconfig
from pathlib import Path

from setuptools import Extension, setup
from setuptools.command.build_ext import build_ext


class NativeBuild(build_ext):
    def build_extension(self, extension):
        root = Path(__file__).resolve().parent
        subprocess.run(
            ["make", "python-library", "BUILD=build", f"PYTHON={shlex.quote(sys.executable)}"],
            cwd=root,
            check=True,
        )
        abi = sysconfig.get_config_var("SOABI")
        suffix = sysconfig.get_config_var("EXT_SUFFIX")
        library = root / "build" / "python" / abi / f"_native_index{suffix}"
        target = Path(self.get_ext_fullpath(extension.name))
        target.parent.mkdir(parents=True, exist_ok=True)
        self.copy_file(str(library), str(target))

        notices = target.parent / "licenses"
        notices.mkdir(exist_ok=True)
        dependencies = root / "build" / "deps"
        lock = root / "utils" / "grammars.lock"
        for line in lock.read_text(encoding="utf-8").splitlines():
            name, version, _ = line.split()
            self.copy_file(
                str(dependencies / name / "LICENSE"), str(notices / f"{name}-{version}.txt")
            )
        unicode_license = dependencies / "tree-sitter/lib/src/unicode/LICENSE"
        self.copy_file(str(unicode_license), str(notices / "unicode.txt"))
        self.copy_file(str(lock), str(notices / lock.name))


setup(
    ext_modules=[Extension("sourcequery._native_index", ["bindings/module.cpp"], language="c++")],
    cmdclass={"build_ext": NativeBuild},
)

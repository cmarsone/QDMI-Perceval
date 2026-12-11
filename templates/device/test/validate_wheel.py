# Copyright (c) 2024 - 2026 QDMI Maintainers
# All rights reserved.
#
# Licensed under the Apache License v2.0 with LLVM Exceptions (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
# https://llvm.org/LICENSE.txt
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS, WITHOUT
# WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied. See the
# License for the specific language governing permissions and limitations under
# the License.
#
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

"""Validate the distributable platform wheel without installing or importing it.

Usage: python test/validate_wheel.py path/to/qdmi_perceval-*.whl
"""

from __future__ import annotations

import argparse
from pathlib import Path, PurePosixPath
from zipfile import ZipFile


def validate_wheel(path: Path) -> None:
    """Reject incomplete or incorrectly tagged artifacts.

    Raises:
        ValueError: The archive violates the platform wheel contract.
    """
    _, python_tag, abi_tag, platform_tag = path.stem.rsplit("-", 3)
    if python_tag != "py3" or abi_tag != "none" or platform_tag == "any":
        msg = "Expected py3-none-<platform> for a shared library without a Python C API"
        raise ValueError(msg)
    if not platform_tag.startswith(("macosx_", "manylinux_", "musllinux_", "linux_")):
        msg = f"Unsupported wheel platform: {platform_tag}"
        raise ValueError(msg)
    with ZipFile(path) as archive:
        names = set(archive.namelist())
        base = "perceval/qdmi/data/"
        required = {
            "perceval/qdmi/__init__.py",
            "perceval/qdmi/__main__.py",
            "perceval/qdmi/py.typed",
            *(base + "include/pcvl_qdmi/" + name for name in ("constants.h", "device.h", "export.h", "types.h")),
            base + "share/cmake/qdmi-perceval/qdmi-perceval-config.cmake",
            base + "share/cmake/qdmi-perceval/qdmi-perceval-config-version.cmake",
            base + "share/cmake/qdmi-perceval/qdmi-perceval-targets.cmake",
        }
        missing = required - names
        if missing:
            msg = f"Missing wheel contents: {sorted(missing)}"
            raise ValueError(msg)
        expected_name = "libqdmi-perceval.dylib" if platform_tag.startswith("macosx_") else "libqdmi-perceval.so"
        libraries = [name for name in names if name in {base + "lib/" + expected_name, base + "lib64/" + expected_name}]
        if len(libraries) != 1:
            msg = f"Expected exactly one native runtime: {libraries}"
            raise ValueError(msg)
        manifest = PurePosixPath(libraries[0]).with_name("qdmi-perceval.qdmi.json")
        if str(manifest) not in names:
            msg = f"Missing QDMI catalogue beside the native runtime: {manifest}"
            raise ValueError(msg)
        for name in names:
            item = PurePosixPath(name)
            if item.is_absolute() or ".." in item.parts:
                msg = f"Unsafe archive path: {name}"
                raise ValueError(msg)
            if item.suffix in {".a", ".lib", ".dll", ".pyd"}:
                msg = f"Unexpected static/import/Windows library: {name}"
                raise ValueError(msg)
        wheels = [name for name in names if name.endswith(".dist-info/WHEEL")]
        if len(wheels) != 1:
            msg = "Expected one WHEEL metadata file"
            raise ValueError(msg)
        metadata = archive.read(wheels[0]).decode()
        if "Root-Is-Purelib: false" not in metadata or "Tag: py3-none-" not in metadata:
            msg = "Wheel metadata must describe a platform library with no Python ABI"
            raise ValueError(msg)
        licenses = [name for name in names if name.startswith(base + "share/licenses/qdmi-perceval/")]
        if len(licenses) < 2:
            msg = "QDMI and nlohmann/json license notices must accompany the native runtime"
            raise ValueError(msg)
    print(f"Validated {path.name}: native runtime, QDMI catalogue, headers, CMake package, licenses, and platform tags")


def main() -> None:
    """Run the wheel archive checks from the command line."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("wheel", type=Path)
    validate_wheel(parser.parse_args().wheel)


if __name__ == "__main__":
    main()

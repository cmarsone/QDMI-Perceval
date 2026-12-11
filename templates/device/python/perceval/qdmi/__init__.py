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

"""Locations of the native QDMI Perceval library and its development files.

The distribution does not require the Perceval Python SDK. It may share the
``perceval`` package directory with that SDK when both distributions are installed.
"""

import sys
from importlib.metadata import distribution
from pathlib import Path

__all__ = [
    "PCVL_QDMI_CATALOG_PATH",
    "PCVL_QDMI_CMAKE_DIR",
    "PCVL_QDMI_DEVICE_ID",
    "PCVL_QDMI_INCLUDE_DIR",
    "PCVL_QDMI_LIBRARY_PATH",
    "__version__",
]


def __dir__() -> list[str]:
    return __all__


def _require_directory(path: Path) -> Path:
    resolved = path.resolve(strict=True)
    if not resolved.is_dir():
        raise NotADirectoryError(resolved)
    return resolved


def _resolve_library(data_dir: Path, platform: str) -> Path:
    names = {"darwin": "libqdmi-perceval.dylib", "linux": "libqdmi-perceval.so"}
    if platform not in names:
        msg = f"QDMI Perceval binary distributions do not support {platform!r}"
        raise ImportError(msg)
    candidates = [data_dir / subdir / names[platform] for subdir in ("lib", "lib64")]
    matches = [path.resolve(strict=True) for path in candidates if path.is_file()]
    if len(matches) != 1:
        msg = f"Expected exactly one {names[platform]} in {data_dir}/lib or lib64"
        raise FileNotFoundError(msg)
    return matches[0]


_dist = distribution("qdmi-perceval")
__version__ = _dist.version
_data = _require_directory(Path(str(_dist.locate_file("perceval/qdmi/data"))))
PCVL_QDMI_LIBRARY_PATH = _resolve_library(_data, sys.platform)
PCVL_QDMI_DEVICE_ID = "perceval.default"
PCVL_QDMI_CATALOG_PATH = PCVL_QDMI_LIBRARY_PATH.with_name("qdmi-perceval.qdmi.json")
if not PCVL_QDMI_CATALOG_PATH.is_file():
    raise FileNotFoundError(PCVL_QDMI_CATALOG_PATH)
PCVL_QDMI_INCLUDE_DIR = _require_directory(_data / "include")
PCVL_QDMI_CMAKE_DIR = _require_directory(_data / "share" / "cmake" / "qdmi-perceval")
del _dist, _data

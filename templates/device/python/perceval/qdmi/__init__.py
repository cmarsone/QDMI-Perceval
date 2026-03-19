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

"""Python wrapper for exposing the QDMI Perceval device library."""

from importlib.metadata import distribution
from pathlib import Path

from ._version import version as __version__

__all__ = ["PCVL_QDMI_CMAKE_DIR", "PCVL_QDMI_INCLUDE_DIR", "PCVL_QDMI_LIBRARY_PATH", "__version__"]


def __dir__() -> list[str]:
    return __all__


dist = distribution("qdmi-perceval")
located_include_dir = dist.locate_file("perceval/qdmi/data/include/pcvl_qdmi")
resolved_include_dir = Path(str(located_include_dir)).resolve(strict=True)

_PCVL_QDMI_DATA = resolved_include_dir.parents[1]
assert _PCVL_QDMI_DATA.exists(), f"PCVL_QDMI_DATA does not exist: {_PCVL_QDMI_DATA}"

_PCVL_QDMI_LIBRARY_DIR = _PCVL_QDMI_DATA / "lib"
if not _PCVL_QDMI_LIBRARY_DIR.exists():
    _PCVL_QDMI_LIBRARY_DIR = _PCVL_QDMI_DATA / "lib64"
assert _PCVL_QDMI_LIBRARY_DIR.exists(), f"PCVL_QDMI_LIBRARY_DIR does not exist: {_PCVL_QDMI_LIBRARY_DIR}"

# the library is the sole file in the lib directory
library_files = list(_PCVL_QDMI_LIBRARY_DIR.glob("*qdmi-perceval*"))
if not library_files:
    msg = f"No QDMI Perceval library found in: {_PCVL_QDMI_LIBRARY_DIR}"
    raise FileNotFoundError(msg)
PCVL_QDMI_LIBRARY_PATH = library_files[0]

PCVL_QDMI_INCLUDE_DIR = _PCVL_QDMI_DATA / "include"
assert PCVL_QDMI_INCLUDE_DIR.exists(), f"PCVL_QDMI_INCLUDE_DIR does not exist: {PCVL_QDMI_INCLUDE_DIR}"

PCVL_QDMI_CMAKE_DIR = _PCVL_QDMI_DATA / "share" / "cmake"
assert PCVL_QDMI_CMAKE_DIR.exists(), f"PCVL_QDMI_CMAKE_DIR does not exist: {PCVL_QDMI_CMAKE_DIR}"

del dist, located_include_dir, resolved_include_dir

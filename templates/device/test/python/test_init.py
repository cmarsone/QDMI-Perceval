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

"""Tests for the Python distribution of the QDMI Perceval device library."""

from __future__ import annotations

import json
import sys
from importlib.metadata import distribution
from pathlib import Path

import pytest

from perceval.qdmi import (
    PCVL_QDMI_CATALOG_PATH,
    PCVL_QDMI_CMAKE_DIR,
    PCVL_QDMI_DEVICE_ID,
    PCVL_QDMI_INCLUDE_DIR,
    PCVL_QDMI_LIBRARY_PATH,
    __version__,
    _resolve_library,
)


def test_version_exists() -> None:
    """Test that __version__ is defined and non-empty."""
    assert __version__
    assert isinstance(__version__, str)
    assert len(__version__) > 0


def test_include_dir_exists() -> None:
    """Test that PCVL_QDMI_INCLUDE_DIR exists and is a directory."""
    assert PCVL_QDMI_INCLUDE_DIR.exists()
    assert PCVL_QDMI_INCLUDE_DIR.is_dir()
    assert "include" in str(PCVL_QDMI_INCLUDE_DIR)


def test_include_dir_has_pcvl_qdmi_headers() -> None:
    """Test that the include directory contains QDMI Perceval headers."""
    pcvl_qdmi_include = PCVL_QDMI_INCLUDE_DIR / "pcvl_qdmi"
    assert pcvl_qdmi_include.exists()
    assert pcvl_qdmi_include.is_dir()


def test_cmake_dir_exists() -> None:
    """Test that PCVL_QDMI_CMAKE_DIR exists and is a directory."""
    assert PCVL_QDMI_CMAKE_DIR.exists()
    assert PCVL_QDMI_CMAKE_DIR.is_dir()
    assert PCVL_QDMI_CMAKE_DIR.name == "qdmi-perceval"
    assert (PCVL_QDMI_CMAKE_DIR / "qdmi-perceval-config.cmake").is_file()
    assert (PCVL_QDMI_CMAKE_DIR / "qdmi-perceval-targets.cmake").is_file()


def test_library_path_exists() -> None:
    """Test that PCVL_QDMI_LIBRARY_PATH exists and is a file."""
    assert PCVL_QDMI_LIBRARY_PATH.exists()
    assert PCVL_QDMI_LIBRARY_PATH.is_file()
    assert "qdmi-perceval" in str(PCVL_QDMI_LIBRARY_PATH)


def test_paths_are_pathlib_objects() -> None:
    """Test that all path variables are pathlib.Path objects."""
    assert isinstance(PCVL_QDMI_INCLUDE_DIR, Path)
    assert isinstance(PCVL_QDMI_CMAKE_DIR, Path)
    assert isinstance(PCVL_QDMI_LIBRARY_PATH, Path)


def test_paths_are_absolute() -> None:
    """Test that all paths are absolute."""
    assert PCVL_QDMI_INCLUDE_DIR.is_absolute()
    assert PCVL_QDMI_CMAKE_DIR.is_absolute()
    assert PCVL_QDMI_LIBRARY_PATH.is_absolute()


def test_library_path_is_a_shared_library_for_the_current_platform() -> None:
    """A linker import/static archive must never be selected as the runtime."""
    expected = "libqdmi-perceval.dylib" if sys.platform == "darwin" else "libqdmi-perceval.so"
    assert PCVL_QDMI_LIBRARY_PATH.name == expected


def test_installed_manifest() -> None:
    """The advertised catalogue identifies the bundled library and requires session configuration."""
    entries = [
        (entry.name, entry.value)
        for entry in distribution("qdmi-perceval").entry_points
        if entry.group == "mqt.core.qdmi.manifests"
    ]
    assert entries == [("perceval", "perceval.qdmi")]
    assert PCVL_QDMI_CATALOG_PATH.is_absolute()
    assert PCVL_QDMI_CATALOG_PATH.is_file()
    assert PCVL_QDMI_DEVICE_ID == "perceval.default"
    assert json.loads(PCVL_QDMI_CATALOG_PATH.read_text(encoding="utf-8")) == {
        "schema-version": 1,
        "qdmi": {
            "devices": [
                {"id": PCVL_QDMI_DEVICE_ID, "library": PCVL_QDMI_LIBRARY_PATH.name, "prefix": "PCVL"},
            ],
        },
    }


def test_runtime_lookup_rejects_ambiguous_or_static_artifacts(tmp_path: Path) -> None:
    """Lookup uses the platform's exact filename rather than the first glob hit."""
    (tmp_path / "lib").mkdir()
    (tmp_path / "lib" / "libqdmi-perceval.a").touch()
    with pytest.raises(FileNotFoundError):
        _resolve_library(tmp_path, "linux")
    expected = tmp_path / "lib" / "libqdmi-perceval.so"
    expected.touch()
    assert _resolve_library(tmp_path, "linux") == expected
    (tmp_path / "lib64").mkdir()
    (tmp_path / "lib64" / expected.name).touch()
    with pytest.raises(FileNotFoundError):
        _resolve_library(tmp_path, "linux")

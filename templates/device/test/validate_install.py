# Copyright (c) 2024 - 2026 QDMI Maintainers
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
"""Install/relocate a native build or consume an installed wheel using CMake.

The consumers are copied outside the checkout, link only the installed public
targets, and run locally without submitting a job or querying a remote platform.
"""

from __future__ import annotations

import argparse
import os
import shutil
import subprocess
from pathlib import Path


def main() -> None:
    """Validate both exported target names and the C/C++ installed interface."""
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--build-dir", type=Path, help="Configured and built native CMake tree")
    mode.add_argument("--cmake-dir", type=Path, help="Exact CMake package directory inside an installed wheel")
    parser.add_argument("--work-dir", type=Path, required=True, help="New or empty verification directory")
    parser.add_argument("--config", help="Build configuration for multi-configuration generators")
    arguments = parser.parse_args()
    work = arguments.work_dir.resolve()
    source = Path(__file__).resolve().parent / "install-consumer"
    if work.exists() and any(work.iterdir()):
        parser.error("--work-dir must be new or empty")
    work.mkdir(parents=True, exist_ok=True)

    # Exclude ambient checkout paths and user package registries. System tools,
    # compilers, and shared system dependencies remain available.
    environment = os.environ.copy()
    for key in ("PYTHONPATH", "CMAKE_PREFIX_PATH", "CMAKE_MODULE_PATH", "LD_LIBRARY_PATH", "DYLD_LIBRARY_PATH"):
        environment.pop(key, None)

    def run(*command: str) -> None:
        subprocess.run(command, check=True, cwd=work, env=environment)  # ruff: ignore[subprocess-without-shell-equals-true]

    configuration = ["--config", arguments.config] if arguments.config else []
    if arguments.build_dir:
        build = arguments.build_dir.resolve()
        original = work / "original-prefix"
        prefix = work / "relocated-prefix"
        for component in ("qdmi-perceval_Runtime", "qdmi-perceval_Development"):
            run("cmake", "--install", str(build), "--prefix", str(original), "--component", component, *configuration)
        original.rename(prefix)
        packages = list(prefix.rglob("qdmi-perceval-config.cmake"))
        if len(packages) != 1:
            parser.error(f"Expected one installed CMake config, found {len(packages)}")
        package = packages[0].parent
        for cmake_file in prefix.rglob("*.cmake"):
            content = cmake_file.read_text(encoding="utf-8")
            if str(original) in content or str(build) in content or str(source.parent.parent) in content:
                parser.error(f"Non-relocatable path in {cmake_file}")
        print("Native installation relocated; no checkout/build paths in exported CMake files.", flush=True)
    else:
        package = arguments.cmake_dir.resolve()
        if not (package / "qdmi-perceval-config.cmake").is_file():
            parser.error("--cmake-dir does not contain qdmi-perceval-config.cmake")

    consumer_source = work / "consumer-source"
    consumer_build = work / "consumer-build"
    shutil.copytree(source, consumer_source)
    run(
        "cmake",
        "-S",
        str(consumer_source),
        "-B",
        str(consumer_build),
        f"-Dqdmi-perceval_DIR={package}",
        "-DCMAKE_BUILD_TYPE=Release",
        "-DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF",
        "-DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY=OFF",
    )
    run("cmake", "--build", str(consumer_build), "--parallel", *configuration)
    test_configuration = ["-C", arguments.config] if arguments.config else []
    run("ctest", "--test-dir", str(consumer_build), "--output-on-failure", "--no-tests=error", *test_configuration)
    print("Installed C, C++ and legacy-target consumers passed without HTTP.", flush=True)


if __name__ == "__main__":
    main()

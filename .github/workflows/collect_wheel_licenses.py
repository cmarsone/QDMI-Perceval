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

"""Collect RPM DSO notices before auditwheel copies dependencies into a wheel.

Used only by Linux packaging CI with the pinned auditwheel version. Record the
external dependency closure that the selected manylinux policy will actually
vendor. Policy-provided system libraries are not redistributed by this wheel.
Missing RPM ownership or notices for a vendored library fail the build.
"""

from __future__ import annotations

import email.generator
import email.parser
import email.policy
import hashlib
import json
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path


def output(*arguments: str) -> str:
    """Run a build-tool query without interpreting it as shell text."""
    return subprocess.run(arguments, check=True, text=True, capture_output=True).stdout


def vendored_dependencies(wheel: Path, policy_base: str) -> tuple[list[Path], str]:
    """Use auditwheel's selected policy to identify the exact grafted closure."""
    # This API is internal to auditwheel. The Linux CI pins 6.6.0, and repair
    # below uses the same explicit policy with no automatic policy upgrade.
    from auditwheel.libc import Libc
    from auditwheel.wheel_abi import analyze_wheel_abi
    from auditwheel.wheeltools import get_wheel_architecture

    architecture = get_wheel_architecture(wheel.name)
    analysis = analyze_wheel_abi(
        Libc.GLIBC,
        architecture,
        wheel,
        frozenset(),
        disable_isa_ext_check=False,
        allow_graft=True,
        requested_policy_base_name=policy_base,
    )
    policy_name = f"{policy_base}_{analysis.policies.architecture.value}"
    policy = analysis.policies.get_policy_by_name(policy_name)
    libraries = analysis.external_refs[policy.name].libs
    if any(path is None for path in libraries.values()):
        raise RuntimeError(
            "An external library required by the selected policy cannot be resolved"
        )
    paths = sorted({Path(path).resolve(strict=True) for path in libraries.values()})
    if any(not path.is_file() for path in paths):
        raise RuntimeError("A required external library is not a file")
    return paths, policy.name


def rpm_identity(name: str) -> dict:
    """Read the installed binary RPM identity and exact originating source RPM."""
    query = (
        "%{NAME}\n%{EPOCHNUM}:%{VERSION}-%{RELEASE}.%{ARCH}\n%{SOURCERPM}\n%{LICENSE}\n"
    )
    identity = output("rpm", "-q", "--qf", query, name).splitlines()
    if len(identity) != 4 or not all(identity) or identity[2] == "(none)":
        raise RuntimeError(f"Incomplete RPM identity or license metadata for {name}")
    return dict(zip(("name", "evra", "source_rpm", "license"), identity, strict=True))


def rpm_license_files(name: str) -> list[Path]:
    """Keep empty declarations distinct from declared files missing on disk."""
    files = sorted(
        {
            Path(path)
            for path in output("rpm", "-q", "--licensefiles", name).splitlines()
        }
    )
    missing = [
        str(path) for path in files if not path.is_absolute() or not path.is_file()
    ]
    if missing:
        raise RuntimeError(f"RPM {name} declares missing license files: {missing}")
    return files


def rpm_notices(libraries: list[Path]) -> tuple[dict, dict]:
    """Collect direct notices or notices from the exact same source RPM."""
    owners: dict[str, list[str]] = {}
    names: set[str] = set()
    for library in libraries:
        packages = output("rpm", "-qf", "--qf", "%{NAME}\n", str(library)).splitlines()
        if not packages or any(not name.strip() for name in packages):
            raise RuntimeError(f"Vendored ELF dependency has no RPM owner: {library}")
        owners[str(library)] = sorted(set(packages))
        names.update(packages)
    packages = {}
    source_packages = None
    for name in sorted(names):
        identity = rpm_identity(name)
        files = rpm_license_files(name)
        providers = [identity] if files else []
        if not files:
            # Some RPM families place shared licenses in a required companion
            # package: e.g. pcre2's DSOs use pcre2-syntax's COPYING/LICENCE.
            # Accept only installed providers built from the *same exact*
            # source RPM, never a similarly named or unrelated package.
            if source_packages is None:
                source_packages = {}
                for line in output(
                    "rpm", "-qa", "--qf", "%{NAME}\t%{SOURCERPM}\n"
                ).splitlines():
                    fields = line.split("\t")
                    if len(fields) != 2:
                        raise RuntimeError("Malformed installed RPM source inventory")
                    source_packages.setdefault(fields[1], set()).add(fields[0])
            for provider in sorted(
                source_packages.get(identity["source_rpm"], set()) - {name}
            ):
                provider_files = rpm_license_files(provider)
                if provider_files:
                    provider_identity = rpm_identity(provider)
                    if provider_identity["source_rpm"] != identity["source_rpm"]:
                        raise RuntimeError(
                            "A license provider's source RPM changed during collection"
                        )
                    providers.append(provider_identity)
                    files.extend(provider_files)
        if not files:
            raise RuntimeError(
                f"RPM {name} has no license files and no installed notice provider "
                f"from the exact source RPM {identity['source_rpm']}"
            )
        packages[name] = {
            "identity": identity,
            "files": sorted(set(files)),
            "notice_providers": providers,
        }
    return packages, owners


def add_notices(unpacked: Path, packages: dict, owners: dict, policy_name: str) -> None:
    """Copy notices and update wheel metadata; wheel pack regenerates RECORD."""
    infos = list(unpacked.glob("*.dist-info"))
    if len(infos) != 1:
        raise RuntimeError("Expected exactly one wheel metadata directory")
    info = infos[0]
    license_root = info / "licenses"
    inventory = {
        "scope": "external libraries vendored by the selected auditwheel policy",
        "policy": policy_name,
        "libraries": owners,
        "packages": [],
    }
    new_headers = []
    for name, package in sorted(packages.items()):
        allowed = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._+-"
        if not name or name in {".", ".."} or any(c not in allowed for c in name):
            raise RuntimeError("Unexpected RPM package name")
        entry = dict(package["identity"])
        entry["notice_providers"] = package["notice_providers"]
        entry["notices"] = []
        for source in package["files"]:
            if not source.is_absolute() or ".." in source.parts:
                raise RuntimeError("Unexpected RPM license path")
            relative = Path("rpm") / name / Path(*source.parts[1:])
            destination = license_root / relative
            destination.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(source, destination)
            entry["notices"].append(
                {
                    "source": str(source),
                    "wheel": relative.as_posix(),
                    "sha256": hashlib.sha256(destination.read_bytes()).hexdigest(),
                }
            )
            new_headers.append(relative.as_posix())
        inventory["packages"].append(entry)
    manifest = license_root / "rpm" / "manifest.json"
    manifest.parent.mkdir(parents=True, exist_ok=True)
    manifest.write_text(
        json.dumps(inventory, indent=2, sort_keys=True) + "\n", encoding="utf-8"
    )
    metadata_path = info / "METADATA"
    metadata = email.parser.BytesParser(policy=email.policy.compat32).parsebytes(
        metadata_path.read_bytes()
    )
    existing = set(metadata.get_all("License-File", []))
    for relative in sorted(set(new_headers) - existing):
        metadata["License-File"] = relative
    with metadata_path.open("wb") as stream:
        writer = email.generator.BytesGenerator(
            stream, policy=email.policy.compat32.clone(max_line_length=0)
        )
        writer.flatten(metadata)


def enrich_and_repair(wheel: Path, destination: Path) -> None:
    """Stage notices, repack with fresh RECORD, then run auditwheel repair."""
    with tempfile.TemporaryDirectory(prefix="qdmi-wheel-notices-") as temporary:
        work = Path(temporary)
        unpacked_parent = work / "unpacked"
        subprocess.run(
            [
                sys.executable,
                "-m",
                "wheel",
                "unpack",
                "--dest",
                str(unpacked_parent),
                str(wheel),
            ],
            check=True,
        )
        roots = list(unpacked_parent.iterdir())
        if len(roots) != 1:
            raise RuntimeError("Expected one unpacked wheel")
        unpacked = roots[0]
        libraries, policy_name = vendored_dependencies(wheel, "manylinux_2_34")
        packages, owners = rpm_notices(libraries)
        add_notices(unpacked, packages, owners, policy_name)
        staged = work / "staged"
        staged.mkdir()
        subprocess.run(
            [
                sys.executable,
                "-m",
                "wheel",
                "pack",
                "--dest-dir",
                str(staged),
                str(unpacked),
            ],
            check=True,
        )
        wheels = list(staged.glob("*.whl"))
        if len(wheels) != 1:
            raise RuntimeError("Expected one repacked wheel")
        destination.mkdir(parents=True, exist_ok=True)
        subprocess.run(
            [
                sys.executable,
                "-m",
                "auditwheel",
                "repair",
                "--plat",
                policy_name,
                "--only-plat",
                "--wheel-dir",
                str(destination),
                str(wheels[0]),
            ],
            check=True,
        )


if __name__ == "__main__":
    if sys.platform != "linux" or len(sys.argv) != 3:
        raise SystemExit("Usage on Linux: collect_wheel_licenses.py WHEEL DESTINATION")
    enrich_and_repair(
        Path(sys.argv[1]).resolve(strict=True), Path(sys.argv[2]).resolve()
    )

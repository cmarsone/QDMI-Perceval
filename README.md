# QDMI-Perceval

QDMI-Perceval implements the QDMI Device C interface for Perceval RPC services. The C++20 library
submits prepared Perceval JSON programs, tracks jobs, and retrieves their results. Its exported
functions use the `PCVL_QDMI_` prefix. An explicit dual rail profile adds logical QDMI sites,
operations, and conversion of supported photon measurements to standard QDMI results.

Start with the [device guide](templates/device/README.md), the
[interface contract](templates/device/docs/contract.md), and the
[client and driver guide](templates/device/docs/driver.md). The
[distribution guide](templates/device/docs/distribution.md) covers installation, Python wheels,
reproducible builds, and artifact verification.

## Build and test

Requirements: CMake 3.28+, a C++20 compiler, libcurl 7.62+ development files, and zlib development
files. CMake obtains the pinned JSON and test dependencies when necessary. From the repository root:

```console
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DBUILD_QDMI_TESTS=ON -DBUILD_QDMI_PERCEVAL_TESTS=ON -DBUILD_QDMI_PERCEVAL_CLOUD_TESTS=OFF
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

The device and client → driver → device tests run without network access or credentials.
Dependency downloads during configuration are separate. The live cloud test requires both a build
option and an explicit runtime opt-in; see the driver guide before submitting an actual experiment.

For a standalone library build, use `cmake -S templates/device -B build-perceval` with tests,
examples, and documentation disabled as shown in the distribution guide. Its QDMI dependency is
pinned to commit `a980004460f8dc2cbadc4c745333ecf45ac99cc2` with an archive SHA256 check. Root
builds use the matching QDMI headers in this checkout.

## Installation and Python

The native installation exports headers, the shared library, and a relocatable CMake package:

```cmake
find_package(qdmi-perceval 0.2 CONFIG REQUIRED)
target_link_libraries(my_application PRIVATE qdmi-perceval::qdmi-perceval)
```

The Python distribution is `qdmi-perceval`; its namespace is `perceval.qdmi`. Python 3.10+ is
required. It provides artifact paths and a command line tool, including
`python -m perceval.qdmi --cmake_dir`. It does not provide a Python job API or require the Perceval
SDK. The wheel contains the Device library; the example QDMI Client driver is built separately
from this repository.

CI builds native code on Linux and macOS, rebuilds wheels from the source archive after removing
the checkout, and installs the results into fresh environments. The wheel policy is Linux x86_64
using `manylinux_2_34` (glibc 2.34+, with the dependency image's CPU requirements) and macOS 11+
arm64/x86_64. Windows and musl wheels are not part of this matrix. Native system-library builds
can have different runtime requirements. CI uploads artifacts for review; it does not publish
packages or run cloud experiments.

## Scope and origins

Programs remain caller-prepared Perceval requests. The adapter does not compile QASM/QIR, infer
qubits or gates from optical mode limits, reconstruct state vectors, or silently postselect results.
See the contract for the supported serialization formats and exact profile semantics.

This repository is based on [MQSS QDMI](https://github.com/Munich-Quantum-Software-Stack/QDMI).
The upstream QDMI specification, generic examples, and historical release notes remain in the tree;
the Perceval implementation lives under `templates/device/`. Generic template generation is
unavailable in this fork: use upstream QDMI to create a different backend.

The project is licensed under [Apache-2.0 WITH LLVM-exception](LICENSE.md). The native installation
also includes the QDMI and nlohmann/json notices. Wheel repair tools must preserve notices for
any bundled runtime dependencies. See [contributing](templates/device/.github/contributing.md),
[changes](CHANGELOG.md), and [upgrade notes](UPGRADING.md).

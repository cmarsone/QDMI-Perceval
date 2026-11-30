# Contributing

<!-- [DOXYGEN] -->

Work on the concrete Perceval backend in `templates/device/`. From the repository root, the main
entry points are the [device guide](../README.md),
[contract](../docs/contract.md),
[driver guide](../docs/driver.md), and
[distribution guide](../docs/distribution.md). The source paths below assume the full repository checkout unless stated otherwise.

## Build and offline tests

Use a C++20 compiler, CMake 3.24+, libcurl 7.62+ development files, and zlib development files.
From the repository root:

```console
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DWARNINGS_AS_ERRORS=ON -DBUILD_QDMI_TESTS=ON -DBUILD_QDMI_PERCEVAL_TESTS=ON -DBUILD_QDMI_PERCEVAL_CLOUD_TESTS=OFF
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

Dependency downloads may need a network connection. The device and driver integration tests use
a simulated transport and clock; they require neither an HTTP server nor credentials. Keep all
normal CI paths independent of cloud accounts. The optional live test requires explicit build
and runtime opt-ins described in the driver guide.

Add regression coverage for changes to validation, ownership, state transitions, topology, result
conversion, and driver forwarding. Exercise meaningful behavior rather than implementation details.
Never include real credentials in fixtures, payloads, or logs.

## Python and distribution checks

From `templates/device/`, run `uv lock --check` and
`uv sync --locked --no-default-groups --group test --no-install-project`. After an intentional
metadata or dependency change, regenerate the lock with `uv lock` and review the result. The
lockfile belongs to `qdmi-perceval`, not the former generic template name.

Use the distribution guide to build the source archive, rebuild its wheel outside the checkout,
and run the Python tests against that installed wheel in a new environment. Tests cover package
paths, CLI output, and the real native C ABI. Verify both native and wheel CMake consumers with
`test/validate_install.py`, and inspect wheel contents with `test/validate_wheel.py`. Do not use an
editable installation as evidence that a wheel is complete.

## Documentation and review

From the repository root:

```console
cmake -S templates/device -B build-docs -DBUILD_QDMI_PERCEVAL_DOCS=ON -DBUILD_QDMI_PERCEVAL_TESTS=OFF -DBUILD_QDMI_PERCEVAL_EXAMPLES=OFF
cmake --build build-docs --target qdmi_perceval_docs
```

Open `build-docs/docs/html/index.html`. Keep public behavior, parameter slots, installation
instructions, and examples consistent. The generic QDMI template generator is disabled in this
fork; use upstream QDMI for a new backend.

Use the repository's clang-format and Python formatting settings. Include the problem, behavior
change, validation results, and any remaining platform limitations in a pull request. Disclose
AI-assisted contributions according to the retained project policy, and review every submitted
change. CI builds Linux/macOS native code, checks locked Python environments, verifies source and
wheel distributions, and uploads documentation for review. Publishing artifacts is a separate
maintainer action.

<!-- [DOXYGEN] -->

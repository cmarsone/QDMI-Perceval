# Contributing

Work on the concrete Perceval backend under `templates/device/`. Keep the
[contract](contract.md), [driver guide](driver.md), and [distribution guide](distribution.md)
consistent with the implementation. The full contributor policy is in the source tree's
`.github/contributing.md` inside that device directory.

## Offline checks

From the repository root, configure and build the native tests with CMake 3.28+ and a C++20
compiler. libcurl 7.62+ development files and zlib development files are required.

```console
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DWARNINGS_AS_ERRORS=ON -DBUILD_QDMI_TESTS=ON -DBUILD_QDMI_PERCEVAL_TESTS=ON -DBUILD_QDMI_PERCEVAL_CLOUD_TESTS=OFF
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

Dependencies may be downloaded during configuration. The device and client-to-driver integration
tests run with simulated transport and require no cloud credentials. Keep normal CI independent
of cloud accounts. Do not include credentials in fixtures or logs.

Add meaningful regression coverage for changes to validation, ownership, state transitions,
profiles, conversion, and driver forwarding. Use the repository's formatting settings and document
public behavior changes.

## Artifact checks

From `templates/device/`, run `uv lock --check` and
`uv sync --locked --no-default-groups --group test --no-install-project`. For an intentional
metadata/dependency update, regenerate the lock and review the diff. The distribution guide
explains how to rebuild a wheel from the source archive outside the checkout, test its real native
ABI in a fresh Python environment, and compile independent C/C++ consumers against both native
and wheel installations.

## Documentation and review

Enable `BUILD_QDMI_PERCEVAL_DOCS` and build `qdmi_perceval_docs` to generate this site. The
[distribution guide](distribution.md) gives exact commands. CI uploads the generated site and
validated distributions for review; publishing them is a separate maintainer action.

Describe the problem, resulting behavior, test results, and platform limitations in pull requests.
Disclose AI assistance according to the retained project policy and review every submitted change.
The generic upstream template generator is disabled in this concrete backend fork.

# Dependencies

The native device requires a C++20 compiler and CMake 3.28 or newer. The tables below describe the
dependencies configured by the project. Dependency acquisition during CMake configuration may need
network access; running the isolated C++ device tests does not.

## Native Library

| Dependency | Version or source | License | Purpose |
| :--- | :--- | :--- | :--- |
| [MQSS QDMI] | Repository headers, or the configured QDMI dependency for a standalone build | Apache-2.0 with LLVM-exception | C interface headers and CMake prefix generation |
| [libcurl] | 7.62 or newer, found with `find_package(CURL 7.62 REQUIRED)` | curl license | HTTP/HTTPS transport and URL validation |
| [nlohmann/json] | 3.12.0 | MIT | Structural JSON parsing, validation, and serialization |
| [zlib] | Installed system development package, found with `find_package(ZLIB REQUIRED)` | zlib license | Decode the bounded legacy Perceval `:PCVL:zip:` result wrapper |

QDMI and nlohmann/json are header-only dependencies; they do not require a separate shared library
at runtime. libcurl and zlib are linked by the native target. HTTPS on Linux additionally needs
a system CA bundle (commonly the distribution's `ca-certificates` package), or an explicit
`SSL_CERT_FILE`. The adapter selects the runtime host's trust store while preserving TLS
verification; it does not bundle a fixed certificate database. Their runtime availability and any
bundled libraries depend on how the binary or wheel is packaged; CMake's discovery alone does not
bundle them. The native converter handles a documented subset of legacy serialization directly;
it does not require the Perceval Python SDK.

When built from the repository root, the device explicitly reuses this repository's QDMI target.
A standalone build downloads the immutable upstream commit
`a980004460f8dc2cbadc4c745333ecf45ac99cc2` (the compatible 1.4.1-dev API baseline), rather than
following `develop` or silently selecting an installed QDMI release. The archive SHA256 is
`dd3c2960008021b8be9bac36773ec359b0218494704988a5119c4e2c5ab8857a`.

To substitute an archive, set **both** `PCVL_QDMI_SOURCE_URL` and `PCVL_QDMI_SOURCE_SHA256`.
For an audited local checkout or offline cache, set `FETCHCONTENT_SOURCE_DIR_QDMI` explicitly.
A parent project may also supply `qdmi::qdmi` before adding the device. These are deliberate source
and ABI overrides: verify compatibility before using a different revision. Historical
`QDMI_REV`, `QDMI_VERSION`, and `QDMI_REPO_OWNER` variables no longer select this dependency.

### First configuration without network access

Offline tests do not imply an offline initial configuration. Setting
`FETCHCONTENT_FULLY_DISCONNECTED=ON` prevents dependency acquisition; it requires their sources
to be available already. CMake 3.30 and newer enforce this requirement through
[CMP0170](https://cmake.org/cmake/help/latest/policy/CMP0170.html). Sources
in another build directory are not reused automatically.

For a first configuration without downloads, explicitly provide existing source directories of
the required versions. From the repository root, with the system development packages installed:

```console
cmake -S . -B build-offline \
  -DBUILD_QDMI_TESTS=ON \
  -DBUILD_QDMI_PERCEVAL_TESTS=ON \
  -DBUILD_QDMI_DOCS=OFF \
  -DBUILD_QDMI_PERCEVAL_DOCS=OFF \
  -DBUILD_QDMI_PERCEVAL_CLOUD_TESTS=OFF \
  -DFETCHCONTENT_FULLY_DISCONNECTED=ON \
  -DFETCHCONTENT_SOURCE_DIR_NLOHMANN_JSON=/absolute/cache/json-3.12.0 \
  -DFETCHCONTENT_SOURCE_DIR_GOOGLETEST=/absolute/cache/googletest-1.17.0
cmake --build build-offline --parallel
ctest --test-dir build-offline --output-on-failure
```

Replace the example paths with your prepared source directories. GoogleTest sources are unnecessary
when both test options are disabled. Root builds reuse the checkout's QDMI target; standalone builds
also need `FETCHCONTENT_SOURCE_DIR_QDMI` pointing to the pinned QDMI revision. Documentation builds
have additional dependencies listed below.

For a normal first configuration that may download dependencies, leave
`FETCHCONTENT_FULLY_DISCONNECTED` at its default `OFF`. To repair a build cache where it was
previously enabled, reconfigure with `-DFETCHCONTENT_FULLY_DISCONNECTED=OFF`, or keep it enabled
and supply the missing source directories explicitly. Build only after configuration succeeds.

The native Runtime component installs the QDMI Apache/LLVM and JSON MIT notices. An overridden
QDMI source can provide `PCVL_QDMI_LICENSE_FILE`; an explicitly supplied JSON target can provide
`PCVL_JSON_LICENSE_FILE` if its notice differs. Shared-library repair and runtime requirements
are covered in the [distribution guide](distribution.md).

## Tests

These dependencies are used for testing and are not runtime dependencies of the device.

| Dependency | Version | License | Purpose |
| :--- | :--- | :--- | :--- |
| [googletest] | 1.17.0 | BSD-3-Clause | C++ tests with an injected transport and clock |
| [pytest] | ≥9.0.1 | MIT | Python package tests |
| [pytest-console-scripts] | ≥1.4.1 | MIT | Python CLI tests |
| [pytest-cov] | ≥7.0.0 | MIT | Python coverage |
| [pytest-sugar] | ≥1.1.1 | BSD-3-Clause | Python test output |
| [pytest-xdist] | ≥3.8.0 | MIT | Parallel Python test execution |

GoogleTest is only required when `BUILD_QDMI_PERCEVAL_TESTS=ON`. Python test dependencies are
declared in the `test` dependency group in `pyproject.toml`. The Python package requires Python
3.10 or newer. It exposes native artifact paths; the Perceval Python SDK is not required by the
native device or its isolated tests.

## Python Packaging

| Dependency | Version | License | Purpose |
| :--- | :--- | :--- | :--- |
| [scikit-build-core] | ≥0.12 | Apache-2.0 | Build the native library and package its artifacts into a wheel |

## Documentation

These dependencies are enabled by `BUILD_QDMI_PERCEVAL_DOCS=ON` and are not runtime dependencies.

| Dependency | Version | License | Purpose |
| :--- | :--- | :--- | :--- |
| [Doxygen] | ≥1.15.0 | GPL-2.0 | Generate API and guide documentation |
| [doxygen-awesome-css] | 2.4.1 | MIT | Documentation theme |

[MQSS QDMI]: https://github.com/Munich-Quantum-Software-Stack/qdmi
[libcurl]: https://curl.se/libcurl/
[nlohmann/json]: https://github.com/nlohmann/json
[zlib]: https://zlib.net/
[googletest]: https://github.com/google/googletest
[pytest]: https://github.com/pytest-dev/pytest
[pytest-console-scripts]: https://github.com/pytest-dev/pytest-console-scripts
[pytest-cov]: https://github.com/pytest-dev/pytest-cov
[pytest-sugar]: https://github.com/Teemu/pytest-sugar
[pytest-xdist]: https://github.com/pytest-dev/pytest-xdist
[scikit-build-core]: https://github.com/scikit-build/scikit-build-core
[Doxygen]: https://doxygen.nl/
[doxygen-awesome-css]: https://github.com/jothepro/doxygen-awesome-css

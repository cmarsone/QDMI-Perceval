# Distribution and installation

## Supported artifacts

The native Device library is C++20 internally and exports a C ABI under `PCVL_QDMI_*`. Its installed
headers are self-contained: an application does not need to download QDMI, JSON, or the device
sources. The shared library requires compatible libcurl and zlib runtimes. libcurl 7.62 is the
minimum; HTTP(S) protocol restrictions also work when a recent SDK is used with an older runtime.
On Linux, runtime CA selection uses a nonempty `SSL_CERT_FILE` override or an available system CA
bundle, so a bundled RPM curl does not depend on an AlmaLinux-only certificate path. An invalid
explicit override fails the request; TLS certificate and hostname verification remain enabled.
Other operating systems keep the native curl trust configuration.

The Python wheel contains this Device library, prefixed headers, CMake configuration, and notices.
It requires Python 3.10+ and exposes `perceval.qdmi` metadata and the `qdmi-perceval` command. It
contains neither Python job bindings nor the example QDMI Client driver, and does not require the
Perceval SDK. The `py3-none` wheel tag describes the Python wrapper; the platform tag still applies
to the native library.

CI targets Linux x86_64 and macOS arm64/x86_64. Linux wheels use the `manylinux_2_34` image because
older selected images provide libcurl below 7.62: glibc 2.34+ and the image's dependency CPU
requirements apply. macOS wheels target macOS 11+ and use the SDK curl/zlib libraries. Windows and
musl wheels are excluded. A source build uses the host's dependencies and can have different
requirements. A platform policy or a configured CI job is not evidence that a particular artifact
has passed on that platform; inspect its job and consumer results before publishing.

## Build and install with CMake

From the repository root, build the standalone device with optional components disabled:

```console
cmake -S templates/device -B build-perceval -DCMAKE_BUILD_TYPE=Release -DBUILD_QDMI_PERCEVAL_TESTS=OFF -DBUILD_QDMI_PERCEVAL_EXAMPLES=OFF -DBUILD_QDMI_PERCEVAL_DOCS=OFF -DBUILD_QDMI_PERCEVAL_CLOUD_TESTS=OFF
cmake --build build-perceval --parallel
cmake --install build-perceval --prefix /absolute/install/prefix --component qdmi-perceval_Runtime
cmake --install build-perceval --prefix /absolute/install/prefix --component qdmi-perceval_Development
```

Development includes headers and CMake exports; Runtime includes the shared library and license
notices. Install both for compiling applications. Runtime system dependencies are not bundled by
`cmake --install`. See [dependencies](dependencies.md) for the pinned QDMI source and explicit
overrides. Initial configuration can download dependencies; the consumers below do not use HTTP.

An application's CMake project can use:

```cmake
find_package(qdmi-perceval 0.2 CONFIG REQUIRED)
add_executable(my_application main.c)
target_link_libraries(my_application PRIVATE qdmi-perceval::qdmi-perceval)
```

Configure it with `-DCMAKE_PREFIX_PATH=/absolute/install/prefix` or set `qdmi-perceval_DIR` to the
exact `share/cmake/qdmi-perceval` directory. Include `<pcvl_qdmi/device.h>` and use its prefixed
functions. The historical `qdmi-perceval` target remains available as an alias. The exported
package does not run `find_dependency` for private implementation dependencies.

On Linux, the wheel's CMake package also supplies a link-time search path for auditwheel's
bundled private libraries. It is computed relative to the installed wheel layout, so consumers
do not need to set an ambient library path. Native installations without a bundle and macOS
installations keep their normal linker configuration.

Verify a native build using a new directory outside the checkout:

```console
python3 templates/device/test/validate_install.py --build-dir build-perceval --work-dir /tmp/pcvl-native-install-check
```

This installs both components, moves the prefix, rejects build/checkout paths in the installed
CMake files, then copies and builds independent C and C++ consumers. The C consumers configure a
logical profile and exercise sites, operations, and job parameters without submitting a job. Both
exported target names must work. Add `--config Release` for multi-configuration generators.

## Lockfile, source archive, and wheel

Run Python packaging commands from `templates/device/`. The committed `uv.lock` resolves this
`qdmi-perceval` project and its test/development groups for the declared Python range. Use a recent
uv (CI pins 0.13.10). Checking or using the lock must not rewrite it:

```console
uv lock --check
uv sync --locked --no-default-groups --group test --no-install-project
```

For an intentional dependency update, edit `pyproject.toml`, run `uv lock`, review the diff, and
repeat the checks. Build-system requirements are declared separately in `[build-system]`; the
application lock is not a bit-for-bit lock of every isolated build tool, compiler, or system
library.

Build the source archive first, then build the wheel from its extracted contents outside the
checkout. The explicit source manifest includes new native files, package data, the lockfile, and
verification tools; it excludes build directories and credentials.

```console
uv build --sdist --out-dir /tmp/pcvl-dist
# Extract the resulting qdmi_perceval-<version>.tar.gz into /tmp/pcvl-source.
# Run the following from the extracted project, not the checkout:
uv build --wheel --out-dir /tmp/pcvl-wheels
```

The isolated build disables tests, examples, docs, and cloud targets. A wheel built directly this
way uses the builder's shared libraries. Distribution CI additionally repairs Linux wheels with
`auditwheel` and macOS wheels with `delocate`, preserving the chosen platform policy. Linux CI
uses the effective auditwheel policy to identify the libraries that will be bundled, then collects
their RPM license files, exact package identities, and checksums into the wheel before repair.
Policy-exempt libraries supplied by the host are not distributed in the wheel. Metadata and
`RECORD` are regenerated, and missing attribution for a bundled library fails the job. CMake
itself only installs QDMI/JSON notices. Do not rename a wheel's platform tag to claim broader
compatibility.

If an RPM stores its shared notices in a companion package, the collector requires an exact
source-RPM match and records the full notice-provider identity in the manifest. A declared
license file missing from the image still fails collection.

Install the result into a new virtual environment, with commands run outside the source tree:

```console
python3 -m venv /tmp/pcvl-wheel-env
/tmp/pcvl-wheel-env/bin/python -m pip install /absolute/path/to/qdmi_perceval-<version>-<tags>.whl
/tmp/pcvl-wheel-env/bin/python -m perceval.qdmi --version
/tmp/pcvl-wheel-env/bin/python -m perceval.qdmi --lib_path
/tmp/pcvl-wheel-env/bin/python -m perceval.qdmi --cmake_dir
```

`--cmake_dir` returns the exact package directory, suitable for `qdmi-perceval_DIR`. The shared
library path resolves a dynamic library deterministically and rejects missing or ambiguous
artifacts. The namespace can coexist with the Perceval SDK, but its job API is separate.

Use the tools shipped in the source archive to inspect the wheel and compile consumers against
its installed data:

```console
python3 test/validate_wheel.py /absolute/path/to/package.whl
/tmp/pcvl-wheel-env/bin/python test/validate_install.py --cmake-dir "$(/tmp/pcvl-wheel-env/bin/python -m perceval.qdmi --cmake_dir)" --work-dir /tmp/pcvl-wheel-consumer
```

Run the copied `test/python/` suite in the fresh environment with the locked test requirements.
It checks metadata, CLI behavior, and the real native C ABI through `ctypes`, including the local
profile and job-parameter flow. Tests must not import an editable installation or use checkout
paths through `PYTHONPATH`. Installing a wheel alone does not establish that its native dependency
load paths are usable; the native consumers and `ctypes` tests provide that check.

## Device discovery with MQT Core {#perceval-mqt-discovery}

The Runtime component installs `qdmi-perceval.qdmi.json` beside the shared library.
The catalogue declares the `perceval.default` device ID and the `PCVL` symbol prefix with a
relative library path. The Python wheel advertises the catalogue under the
`mqt.core.qdmi.manifests` entry point group, so MQT Core can discover it through installed
distribution metadata. Use `qdmi-perceval --catalog_path` to print the path. CMake consumers
can read `QDMI_MANIFEST_NAME` from the installed target.

The catalogue leaves the endpoint, platform, credentials and profile to the application.
When using MQT Core's built-in driver, open `perceval.default` with `base_url`, `token`,
`custom1` for the Perceval platform name, and optionally `custom2` for the dual rail profile
JSON. These custom fields use the Device parameter slots.

To run the installed-wheel integration check, prepare a wheelhouse with a compatible
MQT Core wheel and its dependencies. The example uses MQT Core 4.2.1 with Python 3.11.5 or newer
on a platform for which its wheel is available. The following commands run from the source
archive's extracted directory, with the Perceval wheel already built:

```sh
python3 -m venv /tmp/pcvl-mqt-env
/tmp/pcvl-mqt-env/bin/python -m pip install --no-index \
  --find-links /absolute/path/to/wheelhouse \
  /absolute/path/to/qdmi_perceval-wheel.whl 'mqt-core==4.2.1'
/tmp/pcvl-mqt-env/bin/python -I test/validate_mqt.py
```

Replace the example paths with the actual wheel and wheelhouse. The check uses MQT Core to
discover the installed manifest, open the Device, submit one `CUSTOM1` job to a simulated service
bound to `127.0.0.1`, and read the logical result.
Preparing the wheelhouse may require Internet access. The test itself uses only loopback
HTTP with a test token.

CI runs this check on Linux x86_64 and macOS ARM with Python 3.14 and the repaired Perceval
wheel. The macOS Intel job runs the catalogue and installation checks. MQT Core 4.2.1 provides
binary wheels for the first two platforms.

## CI and documentation

The workflow entry point runs native Debug/Release tests, lock checks on Python 3.10 and 3.14,
standalone source-to-wheel builds, fresh installs, C/C++ consumers, and a Doxygen documentation
build. Linux and both macOS architectures have distribution jobs. Wheel jobs remove the checkout
before building from the source archive. Actions are pinned; normal jobs have read-only repository
permissions and upload artifacts for review. No package publication, automatic documentation
publication, or live cloud experiment is performed. Release-note drafting is manual.

To build the Perceval documentation from the repository root:

```console
cmake -S templates/device -B build-docs -DBUILD_QDMI_PERCEVAL_DOCS=ON -DBUILD_QDMI_PERCEVAL_TESTS=OFF -DBUILD_QDMI_PERCEVAL_EXAMPLES=OFF
cmake --build build-docs --target qdmi_perceval_docs
```

Open `build-docs/docs/html/index.html`. Doxygen and its pinned theme are build dependencies only.
Generic upstream template generation is disabled in this fork because the shipped backend is a
concrete PCVL implementation. Use upstream QDMI to create another backend.

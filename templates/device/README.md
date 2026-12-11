# QDMI Perceval Device

<!-- [DOXYGEN MAIN] -->

A C++20 shared library implementing the QDMI Device interface for Perceval RPC services.
Its exported C functions use the `PCVL_QDMI_` prefix and the generated
`pcvl_qdmi/device.h` header.

The device submits caller-provided Perceval JSON programs, follows remote jobs, retrieves their
results, and exposes platform metadata. The supported program format is
`QDMI_PROGRAM_FORMAT_CUSTOM1`. Results are available as the raw JSON response (`CUSTOM1`) or the
serialized Perceval `results` string (`CUSTOM2`).

An optional adapter profile describes an explicitly declared dual rail logical view. With this
profile the device exposes QDMI sites and operations, and converts supported legacy Perceval
counts, samples, or distributions to standard QDMI histogram, shots, and probability formats.

See the [device contract](docs/contract.md) for parameter validation, JSON ownership, lifecycle,
timeouts, result formats, and error behavior.

<!-- [DOXYGEN MAIN] -->

## Scope

The implementation lives in `templates/device/` within this repository. The repository also
contains the QDMI headers, generic driver and device examples, and upstream QDMI documentation.
The Perceval example calls the Device interface directly; it does not go through the example QDMI
driver.

For applications using the unprefixed QDMI Client API, the
[driver integration guide](docs/driver.md) explains library loading, configuration defaults, and
per-session URL/platform/profile overrides. Client custom parameter slots differ from Device slots.

The device accepts an already prepared Perceval request. The caller is responsible for constructing
and serializing the experiment and for choosing a command supported by the remote platform. The
library validates the request envelope locally; command-specific validation happens at the service.

Site and operation descriptions and standard result conversion require an explicit dual rail
profile. The device never equates optical modes with qubits, derives a gate set from
`available_commands`, or infers hardware capabilities from a mode limit. QASM/QIR compilation,
state-vector reconstruction, and a Python job API remain outside the supported scope. The Python
package exposes paths to the native library, headers, and CMake files.

## Build

Requirements are a C++20 compiler, CMake 3.28 or newer, and libcurl 7.62 or newer with development headers.
CMake also needs the QDMI headers, nlohmann/json 3.12.0, zlib, and GoogleTest when tests are enabled.
Linux installations also need a system CA certificate bundle for HTTPS. The adapter uses a nonempty
`SSL_CERT_FILE` override or a common system bundle; certificate and hostname verification stay
enabled. macOS keeps its native curl trust configuration.
See [Dependencies](docs/dependencies.md) for how these are provided.

Run these commands from the repository root to build the Perceval library, its example, and its tests:

```console
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DBUILD_QDMI_TESTS=OFF -DBUILD_QDMI_PERCEVAL_TESTS=ON
cmake --build build --target qdmi-perceval qdmi-perceval-job-example qdmi-perceval-test --parallel
ctest --test-dir build -C Release --output-on-failure
```

Dependency acquisition during the initial configuration may require network access. The Perceval
test suite itself uses an injected HTTP transport and clock: it opens no network ports and requires
no cloud credentials or remote jobs. The separate cloud smoke-test target is disabled by default
and requires an additional explicit runtime opt-in.

The device can also be configured as a standalone project using `cmake -S templates/device -B
build-perceval`. In that case CMake obtains QDMI through the device's dependency configuration.
Set `BUILD_QDMI_PERCEVAL_TESTS`, `BUILD_QDMI_PERCEVAL_EXAMPLES`, and `BUILD_QDMI_PERCEVAL_DOCS`
explicitly to select the required targets.

## Installation and distribution

See [Distribution and Installation](docs/distribution.md) for complete native install commands,
Python wheels, the lockfile workflow, supported platforms, and independent consumer verification.
Standalone builds pin QDMI commit `a980004460f8dc2cbadc4c745333ecf45ac99cc2` with an archive SHA256;
[Dependencies](docs/dependencies.md) documents explicit source overrides.

After installing both `qdmi-perceval_Runtime` and `qdmi-perceval_Development`, applications can use
`find_package(qdmi-perceval 0.2 CONFIG REQUIRED)` and link `qdmi-perceval::qdmi-perceval`.
The historical `qdmi-perceval` target remains available. Public headers are self-contained.

The `qdmi-perceval` wheel packages the Device library, headers, and CMake configuration for Python
3.10+. `python -m perceval.qdmi --cmake_dir` prints the exact installed package directory.
The wrapper provides artifact paths; it contains neither a Python job API nor the example Client
driver. No Perceval SDK is required.

## Submit a job

The example executable requires a real service URL, a token, a platform name, and a JSON file:

```console
./build/templates/device/examples/qdmi-perceval-job-example "${PCVL_BASE_URL}" "${PCVL_TOKEN}" "${PCVL_PLATFORM_NAME}" templates/device/examples/payload.json
```

Set the three environment variables to values for your service before running the command. This
example performs authenticated remote requests and submits an actual job. Use an experiment and
sampling limits appropriate for your account and platform. The supplied payload contains an opaque
serialized example experiment; its acceptance depends on the remote service and platform.

The example initializes the device, allocates a session, sets `BASEURL`, `TOKEN`, and session
`CUSTOM1` (the platform name), then initializes that session. Initialization checks the configuration
locally and does not authenticate with the service. Authentication is checked on remote requests.

It then creates a job and calls `PCVL_QDMI_device_job_set_programs` with one complete JSON request
in format `CUSTOM1`. It submits the job, polls its status, and reads both result representations
at program index `0`. It frees the job before freeing its session and finalizing the device.

A request envelope has this structure; replace the experiment value with your serialized experiment:

```json
{
  "pcvl_version": "1.1.0",
  "payload": {
    "command": "sample_count",
    "experiment": "<serialized Perceval experiment>",
    "max_shots": 1000,
    "max_samples": 100
  },
  "job_name": "qdmi-example"
}
```

The session supplies `platform_name`. A matching top-level value is accepted; a different value
or any top-level `platform_id` is rejected. Unknown JSON fields are preserved. Setting the QDMI
`SHOTSNUM` parameter overrides `payload.max_shots`, regardless of which parameter is set first.
It does not change `max_samples`.

## Use from C or C++

Include `pcvl_qdmi/device.h` and link the `qdmi-perceval::qdmi-perceval` CMake target. Use the `PCVL_QDMI_*`
functions declared by that generated header. The complete sequence is shown in
[examples/submit_job.cpp](examples/submit_job.cpp).

Outputs follow QDMI's two-call pattern: query the byte count with a null output pointer, allocate
that many bytes, and call again with the allocated buffer. Text properties, metadata, raw results,
shots, and result-key strings include a trailing NUL in their reported size. Numeric result arrays
contain native `size_t` or `double` values, without a terminator. The program passed to
`job_set_programs` and the original program read back with `job_get_program` include one final NUL.

Sessions must outlive all jobs created from them. The caller must serialize calls that use the
same handle. See the [device contract](docs/contract.md) for the detailed state and ownership rules.

## Optional dual rail profile

The [example profile](examples/dual_rail_profile.json) illustrates the adapter-specific version 1
schema. Its site indices, rail pairs, operation, fidelity, and duration are illustrative assertions;
they are not advertised capabilities of any Quandela platform. Use a profile validated for your
own platform, experiment encoding, and returned mode ordering.

Supply the profile JSON through `QDMI_DEVICE_SESSION_PARAMETER_CUSTOM2` before session
initialization. For example, after allocating and configuring `session`, load the JSON file into
`profile_json` and check the status of each call:

```cpp
int configure_profile(PCVL_QDMI_Device_Session session,
                      const std::string &profile_json) {
  const int status = PCVL_QDMI_device_session_set_parameter(
      session, QDMI_DEVICE_SESSION_PARAMETER_CUSTOM2,
      profile_json.size(), profile_json.data());
  if (status != QDMI_SUCCESS) {
    return status;
  }
  return PCVL_QDMI_device_session_init(session);
}
```

Alternatively a provider can publish the same object under `specs.qdmi`. A session-local profile
takes precedence. This is an adapter extension, not an official Perceval platform schema. The
submission example CLI does not accept a profile argument; use the native API to configure one.

In the example, site 7 uses output modes 0 and 1 and site 12 uses modes 2 and 3. Bits follow ascending
site index, most significant bit first: occupation `|1,0,0,1,1,0>` becomes `01`. Mode 4 must contain
its declared ancilla photon, and unmapped mode 5 must be empty. Profile mode indices must match the
actual result occupations, including any removal of herald modes by the producing SDK.

Standard conversion supports the legacy `:PCVL:BSCount:`, `:PCVL:BSSamples:`, and
`:PCVL:BSDistribution:` forms, including their base64/zlib `:PCVL:zip:` wrapper. It does not promise
support for every modern Perceval archive or result format. Any invalid dual rail occupation,
leakage, or ancilla mismatch rejects the complete conversion; no samples are silently dropped and
probabilities are not renormalized. Raw `CUSTOM1` and `CUSTOM2` access remains available.

Existing callers can continue using the JSON program and raw result interfaces without a profile.
If neither the session nor provider supplies one, standard logical topology and converted results
return `QDMI_ERROR_NOTSUPPORTED`.
The [device contract](docs/contract.md) lists the schema, supported conversions, and buffer layouts.

## Python package

The distribution is named `qdmi-perceval`; its module is `perceval.qdmi`. The optional CLI locates
the installed native artifacts:

```console
qdmi-perceval --lib_path
qdmi-perceval --include_dir
qdmi-perceval --cmake_dir
qdmi-perceval --catalog_path
```

These commands do not submit jobs or provide Perceval circuit construction or deserialization.
The installed wheel registers the `perceval.default` catalogue with MQT Core. The
[distribution guide](docs/distribution.md#perceval-mqt-discovery) walks through discovery and
one simulated `CUSTOM1` job using MQT Core's driver.

## Documentation

The [French implementation and testing tutorial](docs/tutorial.fr.md) explains the complete
integration and gives reproducible commands for offline tests, driver integration, installed
consumers, Python wheels, and the optional cloud test.

From the repository root, enable the device documentation and build its Doxygen target:

```console
cmake -S . -B build -DBUILD_QDMI_PERCEVAL_DOCS=ON
cmake --build build --target qdmi_perceval_docs
```

Open `build/templates/device/docs/html/index.html`. With a standalone device build, the equivalent
path is `build-perceval/docs/html/index.html`.

The main guides are the [device contract](docs/contract.md),
[driver integration and optional cloud test](docs/driver.md), [dependencies](docs/dependencies.md),
and [contributing guide](docs/contributing.md).

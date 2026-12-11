# Upgrade Guide

This document describes breaking changes and provides guidance for upgrading between versions. For a
complete list of changes, including minor and patch releases, please refer to the
[changelog](CHANGELOG.md).

## [Unreleased]

### Perceval 0.2 and QDMI 1.4

Rebuild applications and drivers linked to Perceval 0.1 against the 0.2 package. QDMI 1.4 changes
the signature of `job_get_results` by adding the program index. To configure Perceval jobs,
replace the `PROGRAM` and `PROGRAMFORMAT` setters with `job_set_programs` and pass one complete
`CUSTOM1` JSON program. Include exactly one trailing NUL in its size. Use index `0` for
`job_get_program` and `job_get_results`. Program readback preserves the input bytes. Use
`SHOTSNUM` to query or set the effective sampling limit.

The source build now requires CMake 3.28. Use a fresh build directory or refresh existing QDMI
source overrides so they select the pinned 1.4.1-dev revision.

### Perceval distribution and dependency baseline

Standalone builds now pin QDMI commit `a980004460f8dc2cbadc4c745333ecf45ac99cc2`, the matching
1.4.1-dev API baseline. They no longer select `develop` or an implicitly discovered installed
release. Replace old `QDMI_REV` / `QDMI_REPO_OWNER` / `QDMI_VERSION` source overrides with an
explicit `PCVL_QDMI_SOURCE_URL` plus `PCVL_QDMI_SOURCE_SHA256`, an audited
`FETCHCONTENT_SOURCE_DIR_QDMI`, or a parent-provided `qdmi::qdmi` target. Overrides carry their
own API/ABI compatibility responsibility; see the dependency guide.

Installed applications should link `qdmi-perceval::qdmi-perceval`; the historical `qdmi-perceval`
target remains available. Install Runtime and Development components together when compiling.
On Linux, a nonempty `SSL_CERT_FILE` explicitly selects the trust bundle; otherwise common
system bundles are detected before using curl's default. Invalid explicit paths fail requests,
and TLS verification remains enabled. macOS retains its native curl trust configuration.
Public prefixed headers are included, so consumers no longer need QDMI discovery. The CMake
package can move with its prefix. libcurl and zlib runtimes must still be available.

The Python distribution remains `qdmi-perceval`, with namespace `perceval.qdmi` and Python 3.10+.
The corrected lockfile replaces the stale generic project entry. `--cmake_dir` now returns the
exact `share/cmake/qdmi-perceval` package directory; pass it as `qdmi-perceval_DIR`. Library lookup
rejects ambiguous or missing artifacts. The wheel ships a Device plugin and artifact-path helper,
not Python job bindings or the example QDMI Client driver. Its Python tag is `py3-none` with a
native platform tag. CI targets Linux x86_64 manylinux_2_34 and macOS 11+ arm64/x86_64; Windows and
musl wheels are excluded. Inspect runtime requirements before distributing a locally built wheel.

Generic template generation is disabled: this fork's backend cannot be safely transformed by the
former MY-name substitutions. Build `templates/device` directly, or use upstream QDMI to generate
another backend. CI now tests concrete Perceval distributions and uploads documentation without
automatic publication. The live cloud test remains disabled by default.

See [distribution and installation](templates/device/docs/distribution.md) for archive-to-wheel
and clean-install verification commands. Earlier QDMI release sections below are retained upstream
history and do not describe releases of the Perceval Python package.

### Perceval configuration through the example QDMI driver

The example driver still accepts legacy `library prefix` configuration lines. For PCVL devices,
optional default settings can be supplied as `library PCVL base_url platform_name [profile_file]`.
Use double quotes for fields containing spaces. Paths containing directory components and profile
paths are relative to the configuration file's directory; bare library filenames keep the dynamic
loader's search rules. Update older external configurations that relied on resolving relative
library paths against the process working directory. Tokens remain client-session parameters and
do not belong in the driver configuration.

Before client session initialization, set TOKEN and optionally override Perceval defaults using
client CUSTOM1 (base URL), CUSTOM2 (platform name), and CUSTOM3 (profile JSON). These client
extensions apply only to PCVL devices. In particular, client CUSTOM2 is the platform name whereas
native device CUSTOM2 is the profile. Explicit client values override file defaults. The device
continues to validate URLs and profiles locally; an empty Perceval token produces PERMISSIONDENIED.

Malformed, duplicate, and empty configuration files now fail instead of being silently skipped.
Driver initialization and session initialization roll back all temporary resources on error and
can be retried. Device allocation, parameter, and initialization errors are returned unchanged.
Call `QDMI_driver_init` successfully before allocating a session. Driver shutdown is idempotent
and releases outstanding jobs, sessions, and device libraries in that order; handles must not be
used after their session is freed or the driver is shut down.

The optional cloud test is omitted unless `BUILD_QDMI_PERCEVAL_CLOUD_TESTS=ON`. Even then, it
returns skip code 77 without `PCVL_RUN_CLOUD_TEST=1` and all required connection/payload settings.
`PCVL_CLOUD_PREFLIGHT_ONLY=1` validates local inputs and exits before initializing the driver.
The normal integration suite uses a private device DSO and simulated transport, with no cloud
credentials or network requests. See the [driver guide](templates/device/docs/driver.md) for
configuration, preflight, and explicitly enabled live-test commands.

### Optional Perceval logical topology and standard results

Existing programs and raw CUSTOM1/CUSTOM2 results retain their meanings. To expose logical QDMI
sites and operations, provide the adapter's version-1 dual-rail profile as JSON in session CUSTOM2
before initialization, or publish it as `specs.qdmi` in the platform response. A local profile has
priority. This is an adapter extension, not an official Perceval PlatformSpecs field. See the
[profile example](templates/device/examples/dual_rail_profile.json) and
[contract](templates/device/docs/contract.md).

Each declared logical site has an explicit index and two reported output-mode indices. Logical
`0` is occupation `[1,0]` and logical `1` is `[0,1]`. Bitstrings follow ascending logical indices,
most significant bit first. Declare fixed ancilla occupations when present; unassigned modes
default to vacuum. The adapter never derives qubits from a maximum number of optical modes, gates
from acquisition commands, or a logical mapping from an opaque serialized architecture.

The profile declares supported operation tuples and parameters. It does not translate programs
or verify those declarations against physical gate capabilities. Topology handles remain stable
until their session is freed; refreshing platform status does not replace this snapshot.

With a profile, standard QDMI results can be requested for legacy `:PCVL:` measurement formats:
BSCount supplies histogram counts and empirical probabilities, BSSamples additionally preserves
the actual shot order, and BSDistribution supplies probabilities only. No counts or amplitudes
are invented from probabilities. Data outside the declared logical subspace returns NOTSUPPORTED
without silently discarding observations. Malformed converted data can be retried while the
validated raw response remains accessible.

The native build now requires zlib in addition to libcurl and nlohmann/json. Pure support probes
for implemented standard selectors remain local; an actual value/size query may resolve provider
metadata and can return NOTSUPPORTED if no explicit profile or compatible measurement exists.

### Perceval device program and session validation

The Perceval device now requires an HTTP(S) BASEURL, a nonempty Bearer TOKEN, and the platform name
in session parameter CUSTOM1 before session initialization. Initialization is local and does not
authenticate against the cloud.

CUSTOM1 programs must be JSON objects containing a nonempty string `pcvl_version` and an object
`payload` with a nonempty string `command`. The session platform is inserted as `platform_name`;
remove any conflicting platform name and replace `platform_id` with the session platform name.
Command-specific experiment data remains the caller's responsibility.

SHOTSNUM is a positive `size_t` and now overrides `payload.max_shots` regardless of setter order.
It does not change `max_samples`. Both JSON limits, when present, must be positive integers that
fit in `size_t`. SHOTSNUM queries return NOTSUPPORTED when neither the program nor a setter
provides a limit.

Result retrieval refreshes job status as needed. An unfinished or canceled job returns
BADSTATE; CUSTOM2 requires a nonempty string `results`. Cancellation succeeds only after
the server confirms CANCELED; a pending cancellation can return TIMEOUT after ten seconds.
STATUS queries refresh platform information instead of returning a process-global cached status.
Other platform properties are cached within each session.

Device tests use a private fake transport and clock and no longer submit cloud jobs. See the
[Perceval contract](templates/device/docs/contract.md) for buffers, error codes, and unsupported
capabilities.

### No need to link devices against the QDMI header-only library

As of this release, the QDMI header-only library is no longer required to be linked into QDMI device implementations.
Instead, each QDMI device now bundles all necessary headers in its own include directory.
This allows distributing any QDMI device implementation in a truly standalone manner.
You can remove the `qdmi::qdmi` target from the CMake configuration of your device implementation.

To properly resolve the imports, you will need to adjust the header includes in your device implementation.
Any include of the form

```c++
#include <qdmi/constants.h>
```

must be replaced with

```c++
#include <my_qdmi/constants.h>
```

where `my` is the prefix of your device implementation.

### New header for managing exported symbols of device implementations

Device implementations may now be compiled with hidden symbol visibility, which is a common best practice for C++ libraries to reduce symbol clashes and improve load times.
To ensure that all necessary symbols are exported, a new header file `my_qdmi/export.h` (where `my` is the device prefix) is provided as part of the device template.
This header defines a macro for marking symbols for export, and you should use this macro to annotate all public symbols in your device implementation.
Generally, we do this for you, by marking all QDMI interface functions with `MY_QDMI_EXPORT`.

The only thing that device implementations need to do is to provide a compile-definition for `MY_QDMI_device_EXPORTS` and the settings for compiling with hidden symbol visibility:

```cmake
target_compile_definitions(${QDMI_TARGET_NAME} PRIVATE MY_QDMI_device_EXPORTS)
set_target_properties(${QDMI_TARGET_NAME} PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN 1)
```

where `MY` is, again, the device prefix.

### Updated QDMI device template

The QDMI device template has been updated to be compatible with the latest version of the QDMI specification and to include several improvements.
Most importantly, as described above, the device implementation no longer needs to link against the QDMI header-only library and is now built with hidden symbol visibility by default.

Beyond that, the template has been extended to include:

- More precise licensing information
- A default `cache-keys` setup for `uv` to enable automatic rebuilds
- A more user-friendly CLI with exclusive groups for the CLI options
- More default cibuildwheel configuration for broad macOS compatibility and Windows wheel repairs
- Symbol exports on Windows to ensure the device DLL exposes all symbols
- Fixes for the installation instructions so that component-based installation works correctly
- Fixes for running tests on Windows
- Easier coverage collection configuration via the new `qdmi::qdmi_coverage_flags` target

## [1.2.1] - 2025-12-22

### Fix for using Installed Version of QDMI

In order to avoid a mismatch in the target name for the `qdmi_project_warnings` target between the
source and installed versions of QDMI, the target alias has been adjusted. If your project relies on
`qdmi::project_warnings`, you need to change it to `qdmi::qdmi_project_warnings`. More rationale is
available in [the PR description](https://github.com/Munich-Quantum-Software-Stack/QDMI/pull/270).

### Changes to Prefix Handling

The CMake functionality for handling the prefixing of QDMI devices was refactored to improve the
usability and flexibility. Particularly, the `generate_device_defs_executable` CMake function has
been changed to allow the optional specification of the QDMI device target to link via a `TARGET`
keyword argument. Example usage:

```cmake
generate_device_defs_executable("my_prefix" TARGET my_device)
```

This change is expected to be fully backwards compatible.

### Updated QDMI device template

The QDMI device template has been significantly updated to be more useful and provide a fully
fletched starting point for new devices. This includes updating the existing template code with
the latest best practices, including updating the CMake version range to 3.24-4.2 and using C++20
features.

In addition to these basic changes, the template has been extended to include:

- installation instructions for the device library
- boilerplate documentation infrastructure
- a thin Python wrapper for distributing the device implementation
- linter and formatter configuration
- automatic license header generation
- and more.

The corresponding documentation has been updated to reflect these changes.

In addition, the template instantiation workflow has changed: the template files are no longer
written as a side effect of the CMake configure step. Instead, configuration only defines the
prefix and output path, and the actual file generation happens when the explicit build target
`qdmi-template` is invoked (use `qdmi-template-clean` to overwrite an existing output directory).

## [1.2.0] - 2025-12-01

Version 1.2.0 introduces several breaking changes, primarily related to type system improvements,
duration/length unit handling, and API enhancements for neutral atom devices. Please review all
sections carefully when upgrading.

### New Program Formats (Non-Breaking)

Two new program formats were added to the `QDMI_Program_Format` enum to support additional quantum
programming frameworks:

- **`QDMI_PROGRAM_FORMAT_QPY`**: Binary representation of a Qiskit `QuantumCircuit` using the QPY
  format
- **`QDMI_PROGRAM_FORMAT_IQMJSON`**: IQM's proprietary data transfer format serialized as JSON

These additions are backward-compatible and do not require changes to existing code.

### Units for Length and Duration (Breaking Change)

**Breaking Change**: Length and duration properties now use integer types (`int64_t` or `uint64_t`)
instead of `double`, and represent values in device-specific units rather than standard SI units.

#### What Changed

- All duration-related properties now return integer values in device-specific units
- All length-related properties now return integer values in device-specific units
- The raw integer values must be interpreted using unit metadata provided by the device

#### Required Changes for Device Implementations

Device implementations **must** now provide the following properties to define their unit system:

- **`QDMI_DEVICE_PROPERTY_LENGTHUNIT`**: String describing the length unit (e.g., "m", "μm", "nm")
- **`QDMI_DEVICE_PROPERTY_DURATIONUNIT`**: String describing the duration unit (e.g., "s", "ms",
  "ns")
- **`QDMI_DEVICE_PROPERTY_LENGTHSCALEFACTOR`**: Multiplier to apply to apply to raw length values to
  convert to the device's length unit
- **`QDMI_DEVICE_PROPERTY_DURATIONSCALEFACTOR`**: Multiplier to apply to raw duration values to
  convert to the device's duration unit

#### Migration Example

**Before (v1.1.0):**

```c
double t1;
QDMI_device_query_site_property(
      device, site, QDMI_SITE_PROPERTY_T1, sizeof(double), &t1, nullptr);
// T1 time in us
```

**After (v1.2.0):**

```c
uint64_t t1 = 0;
QDMI_device_query_site_property(
  device, site, QDMI_SITE_PROPERTY_T1, sizeof(uint64_t), &t1, nullptr);

double scale_factor = 0.0;
QDMI_device_query_device_property(
  device, QDMI_DEVICE_PROPERTY_DURATIONSCALEFACTOR, sizeof(double),
  &scale_factor, nullptr);

// T1 time in device duration units
double t1_in_device_units = static_cast<double>(t1) * scale_factor;
```

To get the device's duration unit, use the `QDMI_DEVICE_PROPERTY_DURATIONUNIT` property.

```c++
size_t size = 0;
QDMI_device_query_device_property(
  device, QDMI_DEVICE_PROPERTY_DURATIONUNIT, 0, nullptr, &size);
std::string unit(size - 1, '\0');
QDMI_device_query_device_property(
  device, QDMI_DEVICE_PROPERTY_DURATIONUNIT, size, unit.data(),
  nullptr);
```

### Property Naming and New Properties (Partially Breaking)

#### Breaking Change: Property Rename

- **`QDMI_SITE_PROPERTY_ID`** has been renamed to **`QDMI_SITE_PROPERTY_INDEX`** for improved naming
  consistency

**Migration:** Replace all occurrences of `QDMI_SITE_PROPERTY_ID` with `QDMI_SITE_PROPERTY_INDEX` in
your codebase.

#### New Properties (Non-Breaking)

- **`QDMI_OPERATION_PROPERTY_SITES`**: Returns the list of sites to which an operation applies
- **`QDMI_DEVICE_PROPERTY_SUPPORTEDPROGRAMFORMATS`**: Returns the list of supported program formats
  for the device. Devices are highly encouraged to implement support for this property.
- **`QDMI_DEVICE_PROPERTY_PULSESUPPORT`**: Returns the degree of pulse-level control support using
  the `QDMI_Device_Pulse_Support_Level` enum
  - Devices without pulse support should return `QDMI_DEVICE_PULSE_SUPPORT_LEVEL_NONE`
  - Other levels include `LEVEL_SITE`, `LEVEL_CHANNEL`, and `LEVEL_SITEANDCHANNEL`

### Neutral Atom Device Properties (Non-Breaking)

Version 1.2.0 adds comprehensive support for neutral atom quantum computing platforms through a set
of new device, site, and operation properties. These additions are non-breaking and optional for
non-neutral-atom devices.

#### Device-Level Properties

- **`QDMI_DEVICE_PROPERTY_MINATOMDISTANCE`**: Minimum allowed distance between atoms (in device
  length units)

#### Site-Level Properties

- **`QDMI_SITE_PROPERTY_XCOORDINATE`**, **`YCOORDINATE`**, **`ZCOORDINATE`**: Spatial coordinates of
  sites in device coordinate system
- **`QDMI_SITE_PROPERTY_ISZONE`**: Boolean indicating whether a site is a zone (flexible atom
  placement area) or fixed position
- **`QDMI_SITE_PROPERTY_XEXTENT`**, **`YEXTENT`**, **`ZEXTENT`**: Physical extent of zone sites
  (returns `QDMI_ERROR_NOTSUPPORTED` for regular fixed-position sites)
- **`QDMI_SITE_PROPERTY_MODULEINDEX`**, **`SUBMODULEINDEX`**: Hierarchical module/submodule
  assignment for modular device architectures

#### Operation-Level Properties

- **`QDMI_OPERATION_PROPERTY_INTERACTIONRADIUS`**: Radius within which an operation affects nearby
  atoms
- **`QDMI_OPERATION_PROPERTY_BLOCKINGRADIUS`**: Radius within which other operations are blocked
  during execution
- **`QDMI_OPERATION_PROPERTY_ISZONED`**: Boolean indicating whether the operation is applied to a
  zone (area) rather than fixed sites
- **`QDMI_OPERATION_PROPERTY_IDLINGFIDELITY`**: Fidelity of idling atoms within the operation's
  interaction area (relevant for zoned operations)
- **`QDMI_OPERATION_PROPERTY_MEANSHUTTLINGSPEED`**: Average speed for atom movement operations

These properties enable precise modeling of neutral atom device capabilities.

### Job Property Query and Timeout (Breaking Change)

#### New Job Property Query Functions (Non-Breaking)

Two new functions have been added for querying job properties:

- **`QDMI_job_query_property`**: Client-side function to query job properties
- **`QDMI_device_job_query_property`**: Device-side implementation function

These functions allow clients to retrieve job metadata and previously set parameter values, enabling
better job tracking and debugging.

#### Breaking Change: Timeout Parameter Required

**Breaking Change**: The functions `QDMI_job_wait` and `QDMI_device_job_wait` now require an
additional `timeout` parameter.

**Function Signatures:**

```c
// Before (v1.1.0)
int QDMI_job_wait(QDMI_Job job);
int QDMI_device_job_wait(QDMI_Device_Job job);

// After (v1.2.0)
int QDMI_job_wait(QDMI_Job job, size_t timeout);
int QDMI_device_job_wait(QDMI_Device_Job job, size_t timeout);
```

**Timeout Parameter:**

- Type: `size_t`
- Unit: Seconds
- Value `0`: Wait indefinitely (equivalent to old behavior)
- Non-zero: Maximum wait time in seconds
- New return code: `QDMI_ERROR_TIMEOUT` when timeout expires before job completion

**Migration:**

```c
// To maintain v1.1.0 behavior (indefinite wait):
QDMI_job_wait(job, 0);

// Or specify an explicit timeout (e.g., 30 seconds):
int ret = QDMI_job_wait(job, 30);
if (ret == QDMI_ERROR_TIMEOUT) {
    // Handle timeout case
}
```

### Authentication Options (Breaking Change)

#### New Authentication Parameters (Non-Breaking)

Four new authentication options have been added to `QDMI_SESSION_PARAMETER` and
`QDMI_DEVICE_SESSION_PARAMETER` enums to support diverse authentication mechanisms:

- **`QDMI_SESSION_PARAMETER_AUTHFILE`**: Path to a file containing authentication credentials
- **`QDMI_SESSION_PARAMETER_AUTHURL`**: URL endpoint for authentication
- **`QDMI_SESSION_PARAMETER_USERNAME`**: Username for authentication
- **`QDMI_SESSION_PARAMETER_PASSWORD`**: Password for authentication

#### Breaking Change: Enum Value Ordering

**Breaking Change**: The addition of new authentication options has changed the numeric values of
existing enum entries in `QDMI_SESSION_PARAMETER` and `QDMI_DEVICE_SESSION_PARAMETER`.

**Impact:**

- Code that relies on specific numeric values of enum constants will break
- Code using the enum symbolic names will continue to work correctly

**Migration:**

- **Recommended**: Always use symbolic enum names (e.g., `QDMI_SESSION_PARAMETER_HOST`) rather than
  numeric values
- If numeric values were stored or transmitted, update serialization/deserialization code to use
  version-aware mapping

**Device Implementation Requirements:**

- Device implementations should document the authentication parameters they support
- Unsupported parameters should return `QDMI_ERROR_NOTSUPPORTED`
- New parameters are optional; existing authentication mechanisms remain valid

### Job Status Enum Updates (Breaking Change)

**Breaking Change**: The `QDMI_JOB_STATUS` enum values have been reordered to better reflect the
typical job lifecycle progression.

**Impact:**

- Code relying on numeric values of `QDMI_JOB_STATUS` enum constants will break
- Code using symbolic names will continue to work correctly

**Migration:**

- Use symbolic enum names (e.g., `QDMI_JOB_STATUS_QUEUED`) instead of numeric values
- Review any code that performs numeric comparisons or ordering of job status values
- Update serialization/deserialization code to be version-aware

### CMake Version Requirement (Breaking Change)

**Breaking Change**: The minimum required CMake version has been raised from **3.19** to **3.24**.

**Migration:**

- Update your CMake installation to version 3.24 or later
- Update CI/CD pipelines and build documentation to reflect the new requirement
- Most modern Linux distributions and development environments provide CMake 3.24+

**Rationale:** This change enables better build system features and improved dependency management.

### Summary of Breaking Changes

For quick reference, here are all breaking changes in v1.2.0:

1. **Duration/length properties**: Changed from `double` to integer types with device-specific units
2. **`QDMI_SITE_PROPERTY_ID`**: Renamed to `QDMI_SITE_PROPERTY_INDEX`
3. **Job wait functions**: Now require `timeout` parameter
4. **`QDMI_SESSION_PARAMETER` enums**: Reordered due to new authentication options
5. **`QDMI_JOB_STATUS` enum**: Reordered to reflect job lifecycle
6. **CMake**: Minimum version raised to 3.24

[unreleased]: https://github.com/Munich-Quantum-Software-Stack/QDMI/compare/v1.2.1...HEAD
[1.2.1]: https://github.com/Munich-Quantum-Software-Stack/QDMI/compare/v1.2.0...v1.2.1
[1.2.0]: https://github.com/Munich-Quantum-Software-Stack/QDMI/compare/v1.1.0...v1.2.0

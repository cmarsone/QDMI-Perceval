# Changelog

All notable changes to this project will be described in this document. The format is based on a
mixture of [Keep a Changelog] and [Common Changelog].

This project adheres to [Semantic Versioning], with the exception that minor releases may include
breaking changes. Particularly, QDMI device implementations compiled against a particular version
`1.x.y` of the QDMI headers are expected to be compatible with QDMI drivers and, hence, QDMI clients
compiled against any patch release in the `1.x` series, but not necessarily with QDMI drivers and
clients compiled against a different minor or major version.

## [Unreleased]

### Added

- Add repeatable clean-install validation for C, C++, and the historical CMake target, plus wheel
  inspection and installed native ABI tests. CI builds actual Perceval artifacts on Linux/macOS,
  removes the checkout before source-to-wheel builds, and uploads documentation for review.
- Extend the example driver with Perceval URL, platform, and profile defaults plus per-session
  client overrides. Add real dynamic-library client-to-device integration tests and an explicitly
  opt-in cloud executable with offline input preflight coverage.
- Add an explicit dual-rail logical profile through Perceval session CUSTOM2 or provider
  `specs.qdmi`, with stable QDMI sites, declared operations, coupling tuples, and optional timing
  and fidelity metadata. Optical mode limits never imply a qubit count or gate set.
- Convert legacy Perceval BSCount, BSSamples, and BSDistribution results (including base64/zlib
  wrappers) into QDMI histograms, ordered shots, and dense/sparse probabilities using that profile.
  Keep raw results available and reject unsupported encodings without implicit postselection.
- Document the Perceval CUSTOM1 program contract and add deterministic device tests using an
  injected HTTP transport and monotonic clock, without cloud credentials or network access.
- 👷 Add mergify configuration for easier backports and maintenance of release branches ([#355]) ([\@burgholzer])
- 🤖 Add policy for AI usage within the project ([#354]) ([\@burgholzer])

### Changed

- Pin standalone QDMI to immutable commit `1bc79f040ca57b31c8526cc9425478f8ceb632fe` with an
  archive SHA256; require explicit overrides instead of a moving branch or implicit installed API.
- Regenerate the `qdmi-perceval` Python lockfile, include all native sources in source distributions,
  disable optional build targets for wheels, and expose deterministic installed paths.
- Export relocatable `qdmi-perceval::qdmi-perceval` and legacy targets with self-contained headers
  and QDMI/JSON license notices. Define Linux manylinux_2_34 and macOS 11+ wheel policies.
- Retire the generic template generator in this concrete backend fork and remove obsolete
  template CI and automatic documentation publication.
- Make driver and session initialization transactional, propagate device errors, preserve
  configuration order, and release outstanding jobs and sessions before unloading devices.
- Normalize Perceval programs using the session platform and make SHOTSNUM override
  `payload.max_shots`. Validate JSON, typed parameters, response schemas, and state transitions;
  bound polling and cancellation by their remaining deadlines and isolate platform status by session.
- Use nlohmann/json 3.12.0 for Perceval JSON handling and a private RAII libcurl transport.
- Require zlib for bounded decompression of legacy Perceval measurement results.
- 🚸 Export _all_ device headers (incl. `constants.h`) as part of device implementations such that they do not need to link against the header-only QDMI library anymore ([#325]) ([\@ystade], [\@burgholzer])
- 🚸 Increase robustness of the QDMI device template (complete install instructions, uv caching, code cleanup) ([#333]) ([\@burgholzer])
- 🚸 Add a symbol-export header for compiling devices with hidden symbol visibility ([#334]) ([\@burgholzer])
- 📝 Improve contributing guidelines and documentation ([#354]) ([\@burgholzer])
- 📝 Improve documentation of the QDMI device template ([#354]) ([\@burgholzer])

### Fixed

- Resolve shared QDMI Client API references in Device-only Doxygen input using immutable upstream
  source links, preserving installed headers, and fail documentation builds on warnings.
- Avoid GCC's optimized-build false positive in the submission example's file reader and collect
  Linux wheel notices only for libraries actually bundled under the effective auditwheel policy.
- Resolve shared RPM notices through companion packages with an identical source RPM and record
  those providers in the wheel's attribution manifest.
- Supply a relocatable link-time search path for the repaired Linux wheel's private libraries
  when consuming its CMake package from a C or C++ application.
- Select the Linux runtime CA bundle from an explicit `SSL_CERT_FILE` or system trust paths,
  avoiding RPM curl's build-machine certificate path in portable wheels while preserving TLS
  verification. Add offline protocol-version and trust-store regression tests.
- Support HTTP(S)-only protocol restrictions on older supported libcurl runtimes when building
  with a newer SDK, preserving the macOS 11 deployment target.
- Preserve the final character of non-NUL-terminated client parameters and allow zero-byte
  result arrays to pass through the driver to their device implementation.
- Validate Perceval result retrieval without requiring a preceding status check, retain only
  responses valid for the requested format, and keep support probes independent of the network.

## [1.2.1] - 2025-12-22

_If you are upgrading: please see [`UPGRADING.md`](UPGRADING.md#121)._

### Added

- 🚸 Provide compile definitions for inferring device and QDMI versions automatically ([#272])
  ([\@burgholzer])

### Changed

- 🚸 Modernize QDMI device template (C++20, boilerplate docs, installation instructions, Python
  distribution, and more) ([#285]) ([\@burgholzer])
- ♻️ Update example libraries and test targets to C++20 ([#285]) ([\@burgholzer])
- 🚸 Improve prefix handling by making the device target name flexible ([#274], [#275])
  ([\@burgholzer])
- 👨‍💻 Turn off building QDMI documentation by default ([#269]) ([\@burgholzer])

### Fixed

- 🐛 Ensure devices can be instantiated from an installed version of QDMI ([#273]) ([\@burgholzer])
- 🐛 Fix target name mismatch for `qdmi_project_warnings` between source and installed version of
  QDMI ([#270]) ([\@burgholzer])

## [1.2.0] - 2025-12-01

_If you are upgrading: please see [`UPGRADING.md`](UPGRADING.md#120)._

### Added

- ✨ Add comprehensive properties to query neutral atom-based device characteristics and
  capabilities, including site coordinates, zone properties, module/submodule indices, interaction
  and blocking radii, idling fidelity, and shuttling speed ([#198], [#199], [#200], [#203], [#207],
  [#208], [#209], [#211]) ([\@ystade], [\@burgholzer])
- ✨ Add new program formats `QDMI_PROGRAM_FORMAT_QPY` (Qiskit QPY binary format) and
  `QDMI_PROGRAM_FORMAT_IQMJSON` (IQM JSON data transfer format) to the `QDMI_Program_Format` enum
  ([#234]) ([\@burgholzer])
- ✨ Add properties to query the device's duration unit and scale factor for proper interpretation
  of duration values ([#210]) ([\@ystade], [\@burgholzer])
- ✨ Add property to efficiently query the applicability of operations to specific sites ([#207])
  ([\@ystade], [\@burgholzer])
- ✨ Add device property `QDMI_DEVICE_PROPERTY_SUPPORTEDPROGRAMFORMATS` for efficiently querying the
  device's supported program formats ([#252]) ([\@burgholzer])
- ✨ Add device property `QDMI_DEVICE_PROPERTY_PULSESUPPORT` for querying pulse-level control
  support level ([#181]) ([\@mnfarooqi])
- 🚸 Add new functions `QDMI_job_query_property` and `QDMI_device_job_query_property` to support
  querying of job properties, including previously set parameter values ([#160]) ([\@ystade])
- 🚸 Add new authentication options (`AUTHFILE`, `AUTHURL`, `USERNAME`, `PASSWORD`) to
  `QDMI_SESSION_PARAMETER` and `QDMI_DEVICE_SESSION_PARAMETER` enums ([#160]) ([\@ystade],
  [\@burgholzer])
- 🚸 Add additional `QDMI_JOB_STATUS` enum values for improved job lifecycle management ([#160])
  ([\@ystade])
- 📝 Add comprehensive changelog and upgrade guide documentation ([#160]) ([\@ystade],
  [\@burgholzer])

### Changed

- 🚚 **Breaking**: Rename `QDMI_SITE_PROPERTY_ID` to `QDMI_SITE_PROPERTY_INDEX` for improved naming
  consistency ([#160]) ([\@ystade])
- ♻️ **Breaking**: Change types of duration-related properties from `double` to `int64_t` or
  `uint64_t`, representing values in device-specific units ([#210]) ([\@ystade], [\@burgholzer])
- ♻️ **Breaking**: Add required `timeout` parameter (in seconds, 0 for indefinite) to
  `QDMI_device_job_wait` and `QDMI_job_wait` functions ([#160]) ([\@burgholzer])
- 🚸 **Breaking**: Change order of `QDMI_SESSION_PARAMETER` and `QDMI_DEVICE_SESSION_PARAMETER` enum
  values due to new authentication options ([#160]) ([\@ystade], [\@burgholzer])
- 🚸 **Breaking**: Change order of `QDMI_JOB_STATUS` enum values to better reflect the job lifecycle
  ([#160]) ([\@ystade])
- 📦 **Breaking**: Raise minimum required CMake version to 3.24 ([#250]) ([\@burgholzer])
- 🔧 Improve library installation setup and header management for better downstream integration
  ([#228]) ([\@burgholzer])
- 🔧 Set C++ standard on a per-target basis rather than globally ([#165]) ([\@ystade])

### Fixed

- 🐛 Fix incorrect definitions of `QDMI_Site` and `QDMI_Operation` in device template ([#169])
  ([\@ystade])
- 🐛 Add missing `qdmi_project_warnings` target to CMake export configuration ([#214]) ([\@ystade])
- 🐛 Fix bug in example tool causing incorrect behavior ([#218]) ([\@rainij])
- 📝 Re-enable FetchContent for Doxygen and build documentation by default ([#250]) ([\@burgholzer])
- ✏️ Fix typo in error constant naming: `QDMI_ERROR_NOTIMPLEMENTED` ([#195]) ([\@burgholzer])

### Removed

- 🔥 Remove C language example device implementation (C++ implementation remains) ([#165])
  ([\@ystade])

## [1.1.0] - 2025-01-10

_📚 Refer to the
[GitHub Release Notes](https://github.com/Munich-Quantum-Software-Stack/QDMI/releases) for previous
changelogs._

<!-- Version links -->

[unreleased]: https://github.com/Munich-Quantum-Software-Stack/QDMI/compare/v1.2.1...HEAD
[1.2.1]: https://github.com/Munich-Quantum-Software-Stack/QDMI/releases/tag/v1.2.1
[1.2.0]: https://github.com/Munich-Quantum-Software-Stack/QDMI/releases/tag/v1.2.0
[1.1.0]: https://github.com/Munich-Quantum-Software-Stack/QDMI/releases/tag/v1.1.0

<!-- PR links -->

[#355]: https://github.com/Munich-Quantum-Software-Stack/QDMI/pull/355
[#354]: https://github.com/Munich-Quantum-Software-Stack/QDMI/pull/354
[#334]: https://github.com/Munich-Quantum-Software-Stack/QDMI/pull/334
[#333]: https://github.com/Munich-Quantum-Software-Stack/QDMI/pull/333
[#325]: https://github.com/Munich-Quantum-Software-Stack/QDMI/pull/325
[#285]: https://github.com/Munich-Quantum-Software-Stack/QDMI/pull/285
[#275]: https://github.com/Munich-Quantum-Software-Stack/QDMI/pull/275
[#274]: https://github.com/Munich-Quantum-Software-Stack/QDMI/pull/274
[#273]: https://github.com/Munich-Quantum-Software-Stack/QDMI/pull/273
[#272]: https://github.com/Munich-Quantum-Software-Stack/QDMI/pull/272
[#270]: https://github.com/Munich-Quantum-Software-Stack/QDMI/pull/270
[#269]: https://github.com/Munich-Quantum-Software-Stack/QDMI/pull/269
[#252]: https://github.com/Munich-Quantum-Software-Stack/QDMI/pull/252
[#250]: https://github.com/Munich-Quantum-Software-Stack/QDMI/pull/250
[#234]: https://github.com/Munich-Quantum-Software-Stack/QDMI/pull/234
[#228]: https://github.com/Munich-Quantum-Software-Stack/QDMI/pull/228
[#218]: https://github.com/Munich-Quantum-Software-Stack/QDMI/pull/218
[#214]: https://github.com/Munich-Quantum-Software-Stack/QDMI/pull/214
[#211]: https://github.com/Munich-Quantum-Software-Stack/QDMI/pull/211
[#210]: https://github.com/Munich-Quantum-Software-Stack/QDMI/pull/210
[#209]: https://github.com/Munich-Quantum-Software-Stack/QDMI/pull/209
[#208]: https://github.com/Munich-Quantum-Software-Stack/QDMI/pull/208
[#207]: https://github.com/Munich-Quantum-Software-Stack/QDMI/pull/207
[#203]: https://github.com/Munich-Quantum-Software-Stack/QDMI/pull/203
[#200]: https://github.com/Munich-Quantum-Software-Stack/QDMI/pull/200
[#199]: https://github.com/Munich-Quantum-Software-Stack/QDMI/pull/199
[#198]: https://github.com/Munich-Quantum-Software-Stack/QDMI/pull/198
[#195]: https://github.com/Munich-Quantum-Software-Stack/QDMI/pull/195
[#181]: https://github.com/Munich-Quantum-Software-Stack/QDMI/pull/181
[#169]: https://github.com/Munich-Quantum-Software-Stack/QDMI/pull/169
[#165]: https://github.com/Munich-Quantum-Software-Stack/QDMI/pull/165
[#160]: https://github.com/Munich-Quantum-Software-Stack/QDMI/pull/160

<!-- Contributors -->

[\@burgholzer]: https://github.com/burgholzer
[\@ystade]: https://github.com/ystade
[\@mnfarooqi]: https://github.com/mnfarooqi
[\@rainij]: https://github.com/rainij

<!-- General links -->

[Keep a Changelog]: https://keepachangelog.com/en/1.1.0/
[Common Changelog]: https://common-changelog.org
[Semantic Versioning]: https://semver.org/spec/v2.0.0.html
[GitHub Release Notes]: https://github.com/Munich-Quantum-Software-Stack/QDMI/releases

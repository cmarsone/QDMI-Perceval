# Perceval Device Contract {#perceval-device-contract}

This page defines the supported behavior of the native Perceval QDMI Device implementation. It
uses the standard QDMI types and error codes, with functions exported as `PCVL_QDMI_*`.
The contract applies to the Device interface. The [Client and Driver Integration](driver.md) guide
describes how the example driver forwards these capabilities through the unprefixed Client API.

## Supported capabilities

| Area | Supported behavior |
| :--- | :--- |
| Program format | One `QDMI_PROGRAM_FORMAT_CUSTOM1` program per job: a complete Perceval JSON request object |
| Sessions | Explicit service URL, token, and platform name |
| Jobs | Create, configure, submit, inspect, wait, cancel, and retrieve results |
| Results | `QDMI_JOB_RESULT_CUSTOM1`: raw JSON response; `CUSTOM2`: serialized `results` string |
| Logical topology | Explicit dual rail profile: logical qubit sites and declared operations |
| Standard results | Profile-based conversion of supported legacy counts, samples, and distributions |
| Platform information | Name, library versions, status, supported program formats, and custom metadata |

Logical topology and standard result conversion require an explicit profile. The device does not
infer qubits from optical modes, gates from available sampling commands, or connectivity from a
serialized optical architecture. A QASM/QIR compiler, state-vector reconstruction, and a Python
job API remain unsupported. The Python package locates the native artifacts.

## Session configuration and ownership

Call `PCVL_QDMI_device_initialize`, allocate a session, set its parameters, and initialize the
session before creating jobs. These session parameters are required:

| Parameter | Type | Meaning |
| :--- | :--- | :--- |
| `QDMI_DEVICE_SESSION_PARAMETER_BASEURL` | String | Absolute HTTP or HTTPS service URL |
| `QDMI_DEVICE_SESSION_PARAMETER_TOKEN` | Nonempty string | Token used for remote authentication |
| `QDMI_DEVICE_SESSION_PARAMETER_CUSTOM1` | Nonempty string | Perceval `platform_name` |

The optional `QDMI_DEVICE_SESSION_PARAMETER_CUSTOM2` parameter accepts the JSON dual rail profile
described below. Set it before initializing the session.

Through the example driver's Client interface, configure URL with
`QDMI_SESSION_PARAMETER_CUSTOM1`, platform with client `CUSTOM2`, and profile JSON with client
`CUSTOM3`. These client custom slots intentionally differ from the Device slots above. Tokens use
`TOKEN` on both interfaces. Driver configuration defaults and client overrides are documented in
the [driver guide](driver.md).

`BASEURL` must have a host and must not contain credentials (userinfo), a query, or a fragment.
An optional path prefix is permitted. Endpoint paths are joined to this base URL, and platform names
and job identifiers are escaped when inserted into URL paths. Empty values are invalid for all
three parameters. These three strings must not contain embedded NUL bytes or ASCII control characters;
the token must not contain spaces. Platform names must be valid UTF-8, since they are inserted into
JSON programs.

Session initialization validates the configuration locally. It performs no HTTP request and does
not establish whether the token is authorized or the platform exists. These checks happen when a
remote operation is performed. A missing token at initialization returns
`QDMI_ERROR_PERMISSIONDENIED`; a missing base URL or platform returns `QDMI_ERROR_BADSTATE`.
An initialized session cannot be initialized again, and its stored parameters cannot be changed.

For a supported parameter, calling `PCVL_QDMI_device_session_set_parameter` with a null `value`
checks support without changing state or contacting the service. Such support checks also work
after initialization. Actual values must have a valid size and may include one final NUL.

A session owns the configuration referenced by its jobs and must outlive every job created from it.
Free jobs first, then free the session, then finalize the device. Freeing a local job handle does not
cancel its remote job. Calls using the same handle must be serialized by the caller. libcurl's
global state is retained for the library's process lifetime so that one finalization cannot tear
down another active user's transport.

## Linux certificate store

HTTPS keeps certificate-chain and hostname verification enabled. On Linux, the transport uses
`SSL_CERT_FILE` when it is nonempty; an invalid explicit path fails the request rather than silently
falling back. Otherwise it selects an available system CA bundle from common distribution paths.
If no known bundle is present, libcurl's default configuration applies. This avoids retaining the
builder distribution's missing CA path when a repaired wheel is installed on another distribution.
No Python certificate package is required. Other operating systems keep libcurl's native trust
configuration. Certificate failures use the normal transport-error mapping below.

## Optional logical profile

The logical profile is a version 1 extension defined by this adapter. It is not a standard Perceval
`PlatformSpecs` field or a claim that Perceval automatically supplies gate-based capabilities.
A session-local JSON profile set through session `CUSTOM2` takes precedence over a provider profile
published as `specs.qdmi`. Both locations use the same schema. Local configuration is validated
without a cloud request; a provider profile can be resolved lazily from platform metadata.

This example is also available as `examples/dual_rail_profile.json`. All values, including fidelity
and duration, are illustrative declarations. An operator must validate them for the platform and
encoding being exposed:

```json
{
  "version": 1,
  "encoding": "dual_rail",
  "mode_count": 6,
  "qubits": [
    { "index": 7, "modes": [0, 1] },
    { "index": 12, "modes": [2, 3] }
  ],
  "ancillas": [{ "mode": 4, "photons": 1 }],
  "operations": [
    {
      "name": "rz",
      "qubits_num": 1,
      "parameters_num": 1,
      "sites": [[7], [12]],
      "fidelity": 0.99,
      "duration": 10
    }
  ],
  "duration_unit": "ns",
  "duration_scale_factor": 1.0
}
```

`version` must be `1` and `encoding` must be `"dual_rail"`. `mode_count` is the exact number of
occupations in each reported output state, from 1 to 4096. It is not a circuit-size upper
bound. The nonempty `qubits` array maps at most 1024 distinct logical site indices to disjoint pairs of
distinct mode indices. Mode indices must be within `mode_count`; logical indices need not be
consecutive. The optional `ancillas` array declares a fixed photon occupation for each listed
non-qubit mode. All other unmapped modes must be empty.

The mode indices must match the order of occupations returned by the producing SDK or service.
If herald modes have already been removed, the profile must refer to the remaining output layout.
The adapter does not infer this layout from a serialized experiment or automatically remove modes.

`operations` is a required array, may be empty, and contains at most 4096 entries. Each entry has
a unique nonempty `name`, an explicit positive `qubits_num` no greater than the declared qubit
count, `parameters_num` from 0 to 1024, and a nonempty `sites` list of at most 65536 allowed
tuples. Each tuple contains exactly `qubits_num` distinct declared logical site indices; duplicate
tuples are invalid. The profile declares
applicability; the adapter does not infer further allowed tuples. Optional `fidelity` is a finite
number in `[0,1]`. Optional `duration` is a nonnegative `uint64_t` integer in the QDMI raw duration
representation and requires `duration_unit`.
Optional `duration_unit` is one of `s`, `ms`, `us`, `ns`, or `ps`; an explicitly supplied
`duration_scale_factor` is a finite positive multiplier, requires `duration_unit`, and defaults to
`1.0` when omitted.

These are operator or provider assertions. In particular, `specs.constraints.max_mode_count` is a
limit on photonic circuit size, not a logical qubit count, and `specs.available_commands` names
computation or acquisition commands, not a hardware gate set. Neither field generates a profile.

### Standard topology properties

With a profile, the following properties describe its logical view:

| Selector | Representation |
| :--- | :--- |
| `QDMI_DEVICE_PROPERTY_QUBITSNUM` | `size_t`: number of declared logical qubits |
| `QDMI_DEVICE_PROPERTY_SITES` | Array of stable `PCVL_QDMI_Site` handles, in ascending logical index order |
| `QDMI_SITE_PROPERTY_INDEX` | `size_t`: declared logical site index |
| `QDMI_SITE_PROPERTY_ISZONE` | `bool`: `false` |
| `QDMI_SITE_PROPERTY_CUSTOM1` | `size_t[2]`: the site's ordered dual rail mode indices |
| `QDMI_DEVICE_PROPERTY_OPERATIONS` | Array of handles to the declared logical operations |
| `QDMI_OPERATION_PROPERTY_NAME` | Declared operation name, as a NUL-terminated string |
| `QDMI_OPERATION_PROPERTY_QUBITSNUM` | `size_t`: declared operation arity |
| `QDMI_OPERATION_PROPERTY_PARAMETERSNUM` | `size_t`: declared floating-point parameter count |
| `QDMI_OPERATION_PROPERTY_SITES` | Allowed site tuples flattened into an array of site handles |
| `QDMI_OPERATION_PROPERTY_ISZONED` | `bool`: `false` |
| `QDMI_OPERATION_PROPERTY_FIDELITY` | `double`: declared fidelity, when present |
| `QDMI_OPERATION_PROPERTY_DURATION` | `uint64_t`: declared raw duration, when present |
| `QDMI_DEVICE_PROPERTY_COUPLINGMAP` | Union of explicitly declared ordered two-qubit site tuples |
| `QDMI_DEVICE_PROPERTY_DURATIONUNIT` | Declared duration unit, when present |
| `QDMI_DEVICE_PROPERTY_DURATIONSCALEFACTOR` | `double`: duration scale factor when duration units are declared |

The coupling map does not add reverse edges, infer all-to-all connectivity, or derive edges from
operations of another arity. Undeclared optional properties return `QDMI_ERROR_NOTSUPPORTED`.

The logical topology is frozen for the session when resolved. Metadata refreshes do not replace
its handles or alter declared operations. Site and operation handles stay valid until their owning
session is freed. Handles from another session are rejected with `QDMI_ERROR_INVALIDARGUMENT`.
Jobs retain their profile snapshot when created, or when an initially unresolved provider profile
is first resolved for conversion. Later metadata changes do not reinterpret an existing conversion.

Without a session-local or provider profile, data queries for logical topology and standard result
conversion return `QDMI_ERROR_NOTSUPPORTED`; raw platform metadata and raw job results remain
available. A pure null-output/null-size support probe is local and may succeed for an implemented
selector even when no compatible profile or result data has yet been resolved.

## Program format and local validation

Call `PCVL_QDMI_device_job_set_programs` with the format `QDMI_PROGRAM_FORMAT_CUSTOM1` and a
count of one. The byte count includes exactly one trailing NUL. The program contains the complete
JSON request body, including the fields outside `payload`. An embedded NUL, missing terminator, or
malformed JSON returns `QDMI_ERROR_INVALIDARGUMENT`. A valid probe or request for multiple
programs returns `QDMI_ERROR_NOTSUPPORTED`.

The request must be a JSON object containing:

- `pcvl_version`: a nonempty JSON string;
- `payload`: a JSON object containing a nonempty JSON string named `command`.

Required envelope strings must not contain decoded NUL characters.

The caller supplies the experiment, command-specific parameters, and their serialization. The device
does not construct an experiment, deserialize it, or guarantee that a command-specific request will
be accepted by the remote platform. Unknown top-level and nested fields are preserved.

The session's platform name is inserted as the top-level `platform_name`. A caller-provided
`platform_name` must match the session. A conflicting value returns
`QDMI_ERROR_INVALIDARGUMENT`. A top-level `platform_id` is rejected, because selection by ID would
be ambiguous with the session's platform selection.

If `payload.max_shots` or `payload.max_samples` is present, it must be a positive JSON integer
representable by `size_t`. Zero, negative values, floating-point numbers, booleans, strings, and
overflowing integers are invalid. The device preserves `max_samples` as supplied.

### QDMI shot count

`QDMI_DEVICE_JOB_PARAMETER_SHOTSNUM` takes a positive `size_t`, with a buffer size of
`sizeof(size_t)`. It overrides `payload.max_shots`. The result is independent of setter order:

- Set the program, then `SHOTSNUM`: the override replaces the submitted `max_shots`.
- Set `SHOTSNUM`, then the program: the stored override is applied to the new program.

The override never changes `max_samples`. If no override exists, the program's `max_shots` is used
when present. If neither exists, the service chooses its default and the effective shot count is
unknown locally.

All program parameters can be changed only while the job is `CREATED`. Null-value support checks
are local, do not mutate a job, and do not require a network request.

### Job properties

| Property | Returned value |
| :--- | :--- |
| `QDMI_DEVICE_JOB_PROPERTY_ID` | Remote identifier after successful submission |
| `QDMI_DEVICE_JOB_PROPERTY_PROGRAMFORMAT` | `QDMI_PROGRAM_FORMAT_CUSTOM1` after a program is set |
| `QDMI_DEVICE_JOB_PROPERTY_PROGRAMSNUM` | `size_t` value of one after a program is set |
| `QDMI_DEVICE_JOB_PROPERTY_SHOTSNUM` | Effective `size_t` shot count, or `QDMI_ERROR_NOTSUPPORTED` if only the server default is known |

`PCVL_QDMI_device_job_get_program` reads the original program at index `0`, including its
final NUL. The device keeps the normalized JSON used for submission separately, so readback
preserves the input even after a shot override. Nonzero indices return `QDMI_ERROR_OUTOFRANGE`
once a program exists. The Perceval Device reports the status of the whole job through
`job_check`. Per-program status and reattaching to a job by ID are unsupported.

## Submission and status

Submission sends the normalized JSON to `POST /api/job`. HTTP 200, 201, and 202 are accepted only
when the response is a JSON object containing a nonempty string `job_id`. A malformed response or
missing identifier does not produce a successful local submission.

The initial job status is `QDMI_JOB_STATUS_CREATED`. Checking a newly created job returns that
status locally. A successful submission stores its remote ID and moves it to
`QDMI_JOB_STATUS_SUBMITTED`. Repeated submission of that job returns `QDMI_ERROR_BADSTATE`.

Checks of submitted jobs use `GET /api/job/status/{job_id}` and map remote states as follows:

| Remote `status` | QDMI status |
| :--- | :--- |
| `waiting` | `QDMI_JOB_STATUS_QUEUED` |
| `running`, `suspended`, `cancel_requested` | `QDMI_JOB_STATUS_RUNNING` |
| `success`, `completed` | `QDMI_JOB_STATUS_DONE` |
| `canceled` | `QDMI_JOB_STATUS_CANCELED` |
| `error` | `QDMI_JOB_STATUS_FAILED` |

An unrecognized or malformed remote status returns `QDMI_ERROR_FATAL`. It is not interpreted as
progress. Once a terminal status (`DONE`, `CANCELED`, or `FAILED`) has been observed, it remains
stable locally and later checks need not contact the service.

### Waiting

`PCVL_QDMI_device_job_wait(job, timeout)` uses a timeout in seconds. Zero means no overall deadline.
The implementation uses a monotonic clock, and bounds both individual transport calls and polling
sleeps by the remaining deadline. A finite timeout therefore applies to the complete wait operation,
including HTTP requests.

The function returns `QDMI_SUCCESS` when a terminal state is reached, including `FAILED` or
`CANCELED`. Success from `wait` means that waiting finished; inspect the job status to determine the
computation's outcome. It returns `QDMI_ERROR_TIMEOUT` if the deadline expires first.

### Cancellation

Cancellation is a remote operation for submitted jobs. A job in `CREATED` cannot be canceled and
returns `QDMI_ERROR_BADSTATE`. A job already known to be `CANCELED` succeeds without another remote
request. A job already known to be `DONE` or `FAILED` returns `QDMI_ERROR_INVALIDARGUMENT`.

For a pending job, the device sends `POST /api/job/cancel/{job_id}` and, after acceptance, polls the
remote status within a ten-second budget. HTTP 200, 202, and 204 acknowledge the request. The
acknowledgment body is ignored; only the subsequent status response confirms cancellation.
Acceptance of the request does not immediately make the job `CANCELED`:
the remote service may first report `cancel_requested`, or the job may complete before cancellation
takes effect. The observed status determines the local state and return code:

| Observed outcome | Return code |
| :--- | :--- |
| `CANCELED` | `QDMI_SUCCESS` |
| `DONE` before cancellation took effect | `QDMI_ERROR_INVALIDARGUMENT` |
| `FAILED` | `QDMI_ERROR_FATAL` |
| No terminal status before the deadline | `QDMI_ERROR_TIMEOUT` |

After a timeout, callers can continue inspecting the job. The cancellation request may still be
processed by the remote service.

## Results and buffers

Pass program index `0` to `PCVL_QDMI_device_job_get_results`. An out-of-range program index
returns `QDMI_ERROR_OUTOFRANGE`. For a supported selector, an actual result query checks remote
status when necessary. A job that is unfinished, failed, or canceled returns `QDMI_ERROR_BADSTATE`.

For a completed job, the device requests `GET /api/job/result/{job_id}`:

| Result selector | Representation |
| :--- | :--- |
| `QDMI_JOB_RESULT_CUSTOM1` | Original response text, validated as a JSON object |
| `QDMI_JOB_RESULT_CUSTOM2` | Decoded nonempty JSON string from the top-level `results` field |

`CUSTOM1` accepts any valid JSON object. `CUSTOM2` returns the serialized Perceval result unchanged
after JSON string decoding. It does not deserialize the Perceval representation. A missing, empty,
non-string, or NUL-containing `results` field is a remote response error for `CUSTOM2` rather than
a successful empty result. A response invalid for the requested raw format does not replace a
validated raw response. Valid raw results are cached per job. If a standard conversion fails on
malformed measurement data, its next request fetches a replacement while `CUSTOM1` and `CUSTOM2`
keep the validated raw response available for inspection.

To retrieve a string, first pass a null output pointer and obtain its required byte count from
`size_ret`. Allocate that many bytes and call again. The count includes the final NUL, and a
too-small output buffer returns `QDMI_ERROR_INVALIDARGUMENT`.

Passing both a null output pointer and a null `size_ret` checks the result selector and cached job
state locally. For a supported selector, this probe requires a locally observed `DONE` state.
A size query with a non-null `size_ret` can fetch remote status and data. For properties, the
two null pointers likewise distinguish a local probe from a size query.

### Standard result conversion

With a compatible profile, standard QDMI formats are derived from supported legacy Perceval
serializations. A result may be a tagged string directly in outer `results`, or a JSON string
containing an inner `results` field. Up to four wrapper layers, JSON and compression combined, are
unwrapped. The supported tags are `:PCVL:BSCount:`, `:PCVL:BSSamples:`, and
`:PCVL:BSDistribution:`, optionally wrapped in the legacy `:PCVL:zip:` form (base64-encoded zlib data).

The converter implements this legacy subset, not a general Perceval archive reader. Iterations or
`results_list`, `job_context.result_mapping`, modern `pcvlar` archives, unknown tags, annotated
states, and incompatible wrappers return `QDMI_ERROR_NOTSUPPORTED` for standard conversion.
The validated raw response and serialized string remain accessible through `CUSTOM1` and `CUSTOM2`.

For each occupation vector, qubits are visited in ascending logical site index order, most
significant bit first. On an ordered rail pair, `(1,0)` maps to `0` and `(0,1)` maps to `1`.
For the example profile, `|1,0,0,1,1,0>` therefore maps to `01`. Site labels 7 and 12 are logical
indices, not bit positions 7 and 12.

Every output vector must have exactly `mode_count` occupations. Occupations must be valid
nonnegative integers, each qubit must contain exactly one photon across its pair, declared
ancillas must match their fixed photon counts, and every other unmapped mode must contain zero.
An incompatible occupation, leakage outside the logical subspace, or ancilla mismatch rejects the
entire conversion with `QDMI_ERROR_NOTSUPPORTED`. The adapter does not drop events, post-select
successful rows, or renormalize probabilities. Basis states attached to zero counts must also be
valid before the zero count is ignored.

| Legacy source | Standard outputs |
| :--- | :--- |
| `BSCount` | Histogram and empirical probabilities from counts divided by their total |
| `BSSamples` | Ordered shots, histogram, and empirical probabilities |
| `BSDistribution` | Probabilities only |

Counts do not establish original shot order, so `BSCount` cannot produce `SHOTS`. A distribution
does not establish a shot count, so it cannot produce shots or histogram counts. Distribution
probabilities must be finite and lie in `[0,1]`. The mass check accounts for Perceval 1.1's
`simple_float(..., precision=1e-6)` serialization: each positive weight contributes an absolute
rounding bound of `5e-7` for decimal exponent `k <= 3`, or `5e-7 * 10^-k` for `k > 3`, where
`k` is the smallest nonnegative integer such that `weight * 10^k >= 1`. The accepted deviation
from one is `min(1e-9 + sum(rounding_bounds), 1e-4)`. This permits legacy values such as three
weights of `0.333333` without changing any received weight. The adapter never renormalizes an
incomplete or rounded distribution. Malformed serialization and invalid numeric counts or probabilities
return `QDMI_ERROR_FATAL`.
An empty source cannot produce probabilities. State vectors are never inferred from probabilities
or samples and remain unsupported.

### Standard buffer layouts and limits

All required buffer sizes are byte counts. String sizes include one final NUL; numeric arrays
have no terminator. Histogram and sparse-probability keys are sorted lexicographically, and their
numeric values use the same order:

| Result selector | Output buffer |
| :--- | :--- |
| `QDMI_JOB_RESULT_SHOTS` | Comma-separated bitstrings in source sample order, then NUL |
| `QDMI_JOB_RESULT_HIST_KEYS` | Comma-separated observed bitstrings, then NUL |
| `QDMI_JOB_RESULT_HIST_VALUES` | Array of native `size_t` counts |
| `QDMI_JOB_RESULT_PROBABILITIES_SPARSE_KEYS` | Comma-separated bitstrings with nonzero probability, then NUL |
| `QDMI_JOB_RESULT_PROBABILITIES_SPARSE_VALUES` | Array of native `double` probabilities |
| `QDMI_JOB_RESULT_PROBABILITIES_DENSE` | Array of `double` values in binary state order: `00`, `01`, `10`, `11`, etc. |

An empty histogram has an empty key string (`""`, one NUL byte) and a zero-byte count array. Empty
samples likewise produce an empty `SHOTS` string. Probability queries on empty data return
`QDMI_ERROR_FATAL`.

The converter limits an input string and each zlib inflation to 16 MiB, with at most four combined
JSON/compression wrapper layers. Standard QDMI output buffers are limited to 64 MiB. Dense
probabilities are limited to 20 logical qubits, or `2^20` doubles. These are conversion limits; an
otherwise valid raw result remains retrievable when a standard representation cannot be produced.

## Platform properties

The platform name, library versions, and supported program formats are available locally. Remote
metadata is requested for the configured platform from
`GET /api/platforms/{platform_name}/processor`. The compatibility endpoint
`GET /api/platform/{platform_name}` is used only if the primary endpoint returns HTTP 404 or 405.
Server errors and malformed JSON do not trigger this fallback.

| Device property | Meaning |
| :--- | :--- |
| `QDMI_DEVICE_PROPERTY_NAME` | Session platform name |
| `QDMI_DEVICE_PROPERTY_STATUS` | Current remote platform status |
| `QDMI_DEVICE_PROPERTY_SUPPORTEDPROGRAMFORMATS` | Array containing `QDMI_PROGRAM_FORMAT_CUSTOM1` |
| `QDMI_DEVICE_PROPERTY_CUSTOM1` | JSON value of `specs` |
| `QDMI_DEVICE_PROPERTY_CUSTOM2` | JSON value of `perfs` |
| `QDMI_DEVICE_PROPERTY_CUSTOM3` | Complete raw platform response JSON |
| `QDMI_DEVICE_PROPERTY_CUSTOM4` | JSON value of `specs.specific_circuit` |
| `QDMI_DEVICE_PROPERTY_CUSTOM5` | JSON value of `specs.architecture` |

Platform responses must be JSON objects. An absent optional metadata field returns
`QDMI_ERROR_NOTSUPPORTED`, rather than a fabricated value or an empty success. Metadata is cached
per session after a valid response. Reading a status value fetches fresh platform status and requires
a recognized string status; a size-only query can use the locally known scalar size. The state of
one local job does not determine the state of the entire platform.

## Errors and test isolation

Malformed local JSON, invalid scalar sizes, invalid URL configuration, conflicting platform
selection, and invalid sampling limits return `QDMI_ERROR_INVALIDARGUMENT`. Calls that violate the
session or job lifecycle return `QDMI_ERROR_BADSTATE`. Unsupported selectors return
`QDMI_ERROR_NOTSUPPORTED`.

| Remote or transport outcome | QDMI error |
| :--- | :--- |
| HTTP 401 or 403 | `QDMI_ERROR_PERMISSIONDENIED` |
| HTTP 400, 404, or 422, after any applicable endpoint fallback | `QDMI_ERROR_INVALIDARGUMENT` |
| HTTP 409 | `QDMI_ERROR_BADSTATE` |
| HTTP 429, server errors, or other unexpected HTTP responses | `QDMI_ERROR_FATAL` |
| Transport timeout or expired operation deadline | `QDMI_ERROR_TIMEOUT` |
| Other transport failures or malformed remote responses | `QDMI_ERROR_FATAL` |

The tests compile a private runtime that injects HTTP responses, time, and sleeps. They exercise
the same device implementation without real cloud access, credentials, listening ports, or actual
delays. This injection is private to the tests and is not an extension to the exported C ABI.

The separate optional `PercevalCloud` smoke test is excluded by default through
`BUILD_QDMI_PERCEVAL_CLOUD_TESTS=OFF`. Building it does not authorize remote execution: its runtime
guard also requires `PCVL_RUN_CLOUD_TEST=1` and explicit connection/input settings. Its preflight-only
mode validates local inputs and exits before driver initialization. See the [driver guide](driver.md)
for preparation commands, configuration, and the distinct opt-in command that submits a real job.

## Compatibility and primary references

The profile is optional. Existing JSON programs, platform metadata, and `CUSTOM1`/`CUSTOM2` result
access retain their meanings when no profile is configured. To enable logical topology and
standard conversion, explicitly configure session `CUSTOM2` or publish a validated `specs.qdmi`
profile, and request a standard selector supported by the actual result kind. The profile does not
change the submitted Perceval experiment, add gates, or establish that the remote platform can
execute the operator's declarations.

The adapter distinguishes its own profile schema from the following official Perceval concepts:

- [Platform specs](https://github.com/Quandela/Perceval/blob/64ed82f9c5e65f43d5092c92a8e218b255cde41d/perceval/runtime/platform_specs.py)
  describe photonic constraints, command names, and serialized architecture. An architecture is
  not a logical qubit or gate mapping.
- [Constraint checking](https://github.com/Quandela/Perceval/blob/64ed82f9c5e65f43d5092c92a8e218b255cde41d/perceval/runtime/contraint_checker.py)
  compares the circuit's mode count with `max_mode_count`; that bound is not `QUBITSNUM`.
- [Encoding definitions](https://github.com/Quandela/Perceval/blob/64ed82f9c5e65f43d5092c92a8e218b255cde41d/perceval/utils/_enums.py)
  distinguish dual rail from polarization, RAW, and qudit encodings.
- [Perceval 1.1 serialization](https://github.com/Quandela/Perceval/blob/v1.1.0/perceval/serialization/serialize.py)
  defines the legacy result tags and base64/zlib wrapper supported by the converter.
- [Perceval 1.1 sample serialization](https://github.com/Quandela/Perceval/blob/v1.1.0/perceval/serialization/_state_serialization.py)
  preserves sample order through an indexed state table. Support for this format does not imply
  support for every modern SDK archive.

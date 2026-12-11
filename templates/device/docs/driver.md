# Client and Driver Integration {#perceval-driver}

The repository's example driver exposes the unprefixed QDMI Client interface from `qdmi/client.h`.
It loads the Perceval shared library and delegates device calls to its `PCVL_QDMI_*` symbols.
Client code includes `qdmi/client.h` and `qdmi_example_driver.h`, and links `qdmi::example_driver`.
It does not need to call the prefixed Device interface directly.

The Perceval device's [JSON, profile, lifecycle, and result contract](contract.md) still applies
through this driver. The driver adds configuration defaults, client sessions, and owned client job
handles. The submission example in `examples/submit_job.cpp` continues to demonstrate direct Device
access; the optional cloud test described below exercises Client → driver → Perceval Device.

## Driver configuration

Set `QDMI_CONF` to the configuration file path before the first `QDMI_session_alloc`. If the variable is absent,
the driver reads `qdmi.conf` in the current working directory. The configuration file must exist
under the canonical current working directory or the user's existing home directory. The driver
does not change `HOME`.

Each nonempty line has one of these forms:

```text
library prefix
library prefix device_id
library PCVL base_url platform_name
library PCVL base_url platform_name profile_file
```

The two- and three-token forms work with any device prefix. The third field sets the Client
device ID. Existing lines without an explicit ID receive an ID derived from their order in the
configuration. Only `PCVL` accepts the extended four- and five-token forms.
Fields can be double-quoted; quote spaces, `#`, quotes, and backslashes
using the `std::quoted` convention. A `#` outside a quoted field begins a comment. For example:

```text
# Illustrative paths and service; replace them for your installation.
"./lib/libqdmi-perceval.so" PCVL "https://service.example.invalid" "sim:my-platform" "./profiles/my-profile.json"
```

Use the library suffix appropriate to your platform, such as `.so` on Linux or `.dylib` on macOS.
Library paths containing a directory component and relative profile-file paths are resolved against
the configuration file's parent directory. A bare library filename retains the dynamic loader's
normal search behavior; use `./filename` to request resolution relative to the configuration.

The extended fields supply defaults for each session. The profile file contains the adapter's
optional dual rail JSON profile, not a Perceval experiment or a token. Its contents are read during
driver initialization and validated when configuring a Perceval session. Duplicate configured
library/prefix pairs and malformed configuration lines fail initialization.

Do not put tokens in this file: the format has no token field. Pass authentication through the
client session parameter below.

## Client parameters versus Device parameters

The client and Device interfaces use different custom parameter slots:

| Meaning | Client `QDMI_SESSION_PARAMETER_*` | Perceval Device `QDMI_DEVICE_SESSION_PARAMETER_*` |
| :--- | :--- | :--- |
| Authentication token | `TOKEN` | `TOKEN` |
| Service URL | `CUSTOM1` | `BASEURL` |
| Platform name | `CUSTOM2` | `CUSTOM1` |
| Dual rail profile JSON | `CUSTOM3` | `CUSTOM2` |

In particular, **client `CUSTOM2` is the platform name**, whereas **Device `CUSTOM2` is the profile**.
Client `CUSTOM3` accepts the profile JSON text itself, not a filename.

Allocate a client session, set its token and any overrides, then initialize it. An override takes
precedence over the corresponding configuration default and applies to every `PCVL` device in that
client session. It does not change another session. Other device prefixes continue to receive the
token without receiving Perceval-specific custom parameters.

An explicit token parameter is required. Perceval requires a nonempty token. A legacy generic
device may accept an empty token for read-only access, but that does not establish a usable
Perceval session. Actual URL, token, platform, and profile validation is delegated to the Device
implementation; its error code is propagated.

Within the allocated client session, a setter with a null `value` performs a local support check.
It does not initialize a backend or make an HTTP request. Setters must be used before client session
initialization. This differs from the Perceval Device setters, whose null-value support probes can
also be used after initialization.

## Lifecycle and errors

Use the client API in this order:

1. Choose `QDMI_CONF`. The first `QDMI_session_alloc` initializes the driver. Applications may
   also initialize this example driver explicitly with `QDMI_driver_init`.
2. Allocate a session with `QDMI_session_alloc` and set its token and optional Perceval overrides.
3. Call `QDMI_session_init` and enumerate `QDMI_SESSION_PROPERTY_DEVICES` using the two-call buffer
   pattern. Each returned `QDMI_Device` belongs to that client session.
4. Query device capabilities, create a job, and call `QDMI_job_set_programs` with one
   NUL-terminated JSON program in format `CUSTOM1`. Submit once, wait or check, then retrieve
   results with `QDMI_job_get_results` at program index `0`.
5. Free jobs, free the session, and call `QDMI_driver_shutdown`.

All returned status codes must be checked. Library loading and device initialization are
transactional: on failure, resources created during that attempt are released and no partially
initialized device list is published. A failed client session initialization leaves the session
allocated, so callers can correct its parameters and retry. These initialization retries do not
submit a remote job. The driver does not automatically retry a failed job submission.

Freeing a session invalidates its device handles and frees remaining local jobs before backend
sessions. Driver shutdown performs the corresponding cleanup before finalizing and unloading
libraries. Freeing local handles does not cancel remote jobs. Callers should still explicitly free
jobs before sessions, retain sessions while using device/site/operation handles, and serialize
driver API calls, including calls using different sessions. The example driver does not provide
concurrent access to its shared handle registries.

## Optional cloud smoke test

The `qdmi-perceval-cloud-test` executable uses only the public Client API and driver for remote
operations. It is separate from the offline test suite and is **not built by default**.
These commands show how an operator can prepare it; they do not run a job:

```console
cmake -S . -B build-cloud -DBUILD_QDMI_TESTS=OFF -DBUILD_QDMI_PERCEVAL_TESTS=OFF -DBUILD_QDMI_PERCEVAL_CLOUD_TESTS=ON
cmake --build build-cloud --target qdmi-perceval-cloud-test --parallel
```

When enabled at build time, CTest registers `PercevalCloud` with label `cloud`. At runtime the
executable exits with skip code 77 before driver initialization unless `PCVL_RUN_CLOUD_TEST=1` and
all four required connection/input variables are nonempty:

| Variable | Meaning |
| :--- | :--- |
| `PCVL_BASE_URL` | Service base URL |
| `PCVL_TOKEN` | Authentication token |
| `PCVL_PLATFORM_NAME` | Platform to use |
| `PCVL_PAYLOAD_FILE` | JSON file containing a real experiment and command |
| `PCVL_PROFILE_FILE` | Optional validated logical profile JSON file |
| `PCVL_CLOUD_TIMEOUT_SECONDS` | Optional positive integer from 1 to 3600; defaults to 120 |
| `PCVL_EXPECT_STANDARD_RESULTS` | Set to `1` to require standard result checks; requires `PCVL_PROFILE_FILE` |
| `PCVL_CLOUD_PREFLIGHT_ONLY` | Set to `1` to validate local inputs and exit before driver/network operations |

The same build also registers `PercevalCloudPreflight`, an offline test using deliberately fake
connection settings and experiments. Its fifteen cases cover opt-in guards, valid input, malformed
JSON, missing experiments, invalid profiles and URLs, size limits, and timeout/boolean options.
Every child process is forced into preflight-only mode. This test never submits a job or needs
credentials, even when the live test is skipped.

Supply credentials through the current process environment. The executable does not print URLs,
tokens, file contents, or nested exception messages. It may print the submitted job ID and numeric
QDMI error codes.

After setting the required variables, an operator can run **local preflight only**:

```console
PCVL_RUN_CLOUD_TEST=1 PCVL_CLOUD_PREFLIGHT_ONLY=1 ctest --test-dir build-cloud -R '^PercevalCloud$' --output-on-failure
```

Preflight validates the HTTP/HTTPS URL locally with libcurl's URL parser, checks the platform's
UTF-8 representation, and reads each payload/profile file with a 16 MiB limit. It checks the JSON
envelope, accepts only `samples`, `sample_count`, or `probs`, requires a
nonempty serialized `experiment`, rejects conflicting platform selection and invalid sampling
limits, validates an optional logical profile, and checks the timeout. It cannot prove that a
serialized experiment is meaningful, that a platform supports it, or that authentication will
succeed. No driver is initialized in preflight-only mode.

To submit a real job, an operator must deliberately run the separate command below. It performs
authenticated requests and can consume platform resources. Choose a known valid experiment and
sampling limits appropriate to the account; the illustrative dual rail profile is not a declaration
of any real platform's capabilities.

```console
PCVL_RUN_CLOUD_TEST=1 PCVL_CLOUD_PREFLIGHT_ONLY=0 ctest --test-dir build-cloud -R '^PercevalCloud$' --output-on-failure
```

The test writes a temporary two-token `qdmi.conf` under the current working directory, uses client
overrides for URL/platform/profile, and restores `QDMI_CONF` during cleanup. The token is never
written to the configuration file. It verifies exactly one loaded device, its name/status, optional
logical qubit count, submission ID, terminal `DONE` status, and both raw result formats. With standard
checks enabled it validates sparse probability mass and, for count/sample commands, agreement with
the histogram; a `probs` result must not invent histogram counts or shots.

For `sample_count` with a one-qubit profile, enable `PCVL_EXPECT_STANDARD_RESULTS=1` and run CTest
with `-V` to display the counts for `0` and `1`. The cloud section of the
[French tutorial](tutorial.fr.md) contains a reproducible two-mode example.

The test submits once and waits for the configured deadline. If a later error leaves the job
potentially pending, cleanup makes one bounded cancellation attempt through the Client API before
freeing local resources. A wait timeout uses that same attempt, without a duplicate cancellation
POST during cleanup. Jobs already known to be terminal need no cancellation. Cancellation may fail
or remain pending, so the reported job ID remains useful for checking the service. CTest also
imposes a 3780-second process timeout. Neither a local failure nor cleanup automatically retries the
submission.

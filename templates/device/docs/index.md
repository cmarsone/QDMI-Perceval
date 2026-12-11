# QDMI Perceval Device {#mainpage}

<!-- IMPORTANT: Keep the line above as the first line and do not remove the label above. -->

<!-- The label is needed to set this page as the main page in Doxygen. -->
<!-- This file is a static page and included in the CMakeLists.txt file. -->

The QDMI Perceval Device is a C++20 shared library implementing the QDMI Device C interface
for Perceval RPC services. Its exported functions use the `PCVL_QDMI_` prefix and the generated
`pcvl_qdmi/device.h` header.

It submits caller-prepared JSON programs, follows remote jobs, retrieves raw results, and exposes
platform metadata. An explicit dual rail profile adds logical QDMI sites and operations, and
conversion of supported legacy photon measurements to standard histogram, shots, and probability
formats. The adapter does not infer qubits or gates from optical mode limits.

## How to Use this Documentation?

This documentation is organized to help you quickly find what you need while implementing and
maintaining your device.

### Project Guides

Start with the [French implementation and testing tutorial](tutorial.fr.md) for a guided tour of
the architecture, photonic mapping, offline tests, driver, native installation, wheels, and optional
cloud validation.

Read the [Perceval Device Contract](contract.md) before using the native interface. It describes
the JSON program format, session configuration, job lifecycle, results, timeouts, and error codes.

Use the [Client and Driver Integration](driver.md) guide to load the device through the QDMI
Client interface, configure per-session overrides, and prepare the optional cloud smoke test.

Use the [Distribution and Installation](distribution.md) guide for native CMake packages,
Python wheels, clean-environment consumers, and CI artifact checks.

Use the [Dependencies](dependencies.md) page for the native, build, test, and documentation
requirements. The device's `README.md` contains build commands and a runnable submission example.

### Development

If you plan to contribute to this project, start with the [Contributing](contributing.md) guide.

### API Details

The local API reference documents the `PCVL_QDMI_*` Device interface exported by this library.
References to the separate QDMI Client interface link to the
[upstream client header at the pinned API baseline](https://github.com/Munich-Quantum-Software-Stack/QDMI/blob/a980004460f8dc2cbadc4c745333ecf45ac99cc2/include/qdmi/client.h).
Those unprefixed client functions belong to a QDMI driver; they are not exports of the Perceval
device library. The shared QDMI type documentation refers to both interfaces.

For C and C++ API details generated from public header comments, use the [Interfaces](topics.html)
documentation and the [Header Reference](files.html).

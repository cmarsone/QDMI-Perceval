# Perceval Backend

This fork provides a concrete Perceval backend under `templates/device/`. Despite the historical
directory name, its `PCVL` identifiers and Python namespace are not generic placeholders.

Build it directly:

```console
cmake -S templates/device -B build-perceval -DBUILD_QDMI_PERCEVAL_TESTS=OFF -DBUILD_QDMI_PERCEVAL_EXAMPLES=OFF -DBUILD_QDMI_PERCEVAL_DOCS=OFF -DBUILD_QDMI_PERCEVAL_CLOUD_TESTS=OFF
cmake --build build-perceval --parallel
```

Read the [device guide](../templates/device/README.md),
[contract](../templates/device/docs/contract.md), and
[distribution guide](../templates/device/docs/distribution.md) for configuration, installation,
Python packaging, and offline verification. Standalone builds use an immutable, hash-checked QDMI
revision; they do not follow `develop`.

`QDMI_GENERATE_TEMPLATE=ON` and direct invocation of `cmake/GenerateTemplate.cmake` fail before
writing files. The old renaming algorithm cannot correctly transform this concrete implementation.
To create another device implementation, use the
[upstream QDMI project](https://github.com/Munich-Quantum-Software-Stack/QDMI) and its generic
template documentation. The upstream tutorial retained here describes that separate workflow.

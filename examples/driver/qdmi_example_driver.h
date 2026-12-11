/*
 * Copyright (c) 2024 - 2025 Munich Quantum Software Stack Project
 * All rights reserved.
 *
 * Licensed under the Apache License v2.0 with LLVM Exceptions (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 * https://github.com/Munich-Quantum-Software-Stack/QDMI/blob/develop/LICENSE.md
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS, WITHOUT
 * WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied. See the
 * License for the specific language governing permissions and limitations under
 * the License.
 *
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 */

/** @file
 * @brief An example driver implementation in C++.
 *
 * @details Configuration is read from the file named by QDMI_CONF (default:
 * qdmi.conf). The existing restriction to files under the current directory or
 * HOME also applies to this configuration file. Each non-comment line has one
 * of these forms, using C++ std::quoted double-quoted strings when needed:
 * @code
 * library prefix
 * library prefix device_id
 * library PCVL base_url platform_name
 * library PCVL base_url platform_name profile_file
 * @endcode
 * Whitespace separates fields; # starts a comment outside quotes. Library paths
 * containing a directory component and all profile paths are resolved relative
 * to the configuration file's directory. Bare library filenames retain the
 * operating system loader's search rules. Duplicate library/prefix pairs and
 * device IDs, malformed lines, and configurations with no device fail
 * initialization transactionally. Without an explicit ID, the driver assigns
 * device.N based on the one-based position among configured devices. The
 * optional Perceval extension
 * is accepted only for PCVL. No token belongs in this file. The profile file is
 * read as opaque text (maximum 16 MiB); the Perceval device validates its JSON
 * when the client session is initialized. Empty default URL/platform fields
 * may be written as "" and supplied later through client parameters.
 *
 * The client must set QDMI_SESSION_PARAMETER_TOKEN before session_init. Empty
 * tokens open generic devices read-only. For PCVL, an empty token is left unset
 * so the native session reports its missing-token permission error. Client
 * string parameters accept a buffer with or without one final NUL; embedded
 * NUL bytes are invalid. The example driver additionally defines these client
 * session parameters for PCVL devices only:
 * - CUSTOM1: BASEURL, forwarded to QDMI_DEVICE_SESSION_PARAMETER_BASEURL.
 * - CUSTOM2: platform name, forwarded to device session CUSTOM1.
 * - CUSTOM3: opaque profile JSON (maximum 16 MiB), forwarded to device CUSTOM2.
 * Explicit client values override configuration defaults, including explicit
 * empty values, whose validity is decided by the device. CUSTOM4/5 are not
 * supported. Null-value parameter probes are local; setters/probes after
 * successful session initialization return QDMI_ERROR_BADSTATE.
 *
 * Devices are enumerated in configuration order. A failed client session_init
 * releases every temporary native session and may be retried. Freeing a client
 * session first frees its remaining jobs, then its native device sessions.
 * Shutdown performs the same cleanup before finalizing/unloading libraries and
 * is idempotent. All handles become invalid when their session is freed or the
 * driver is shut down. Calls using driver state must be serialized by callers.
 * The driver uses QDMI 1.4 Device libraries.
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Initialize the QDMI driver.
 * @details Optional explicit initialization of the example driver.
 * QDMI_session_alloc also initializes it on first use. The Client ABI version
 * query is available before initialization.
 * @return @ref QDMI_SUCCESS if the driver was initialized successfully.
 * @return @ref QDMI_ERROR_BADSTATE if the driver is already initialized.
 * @return @ref QDMI_ERROR_INVALIDARGUMENT for malformed configuration.
 * @return A device error unchanged if its initialization fails.
 * @return @ref QDMI_ERROR_FATAL if an unexpected error occurred.
 */
int QDMI_driver_init();

/**
 * @brief Shutdown the QDMI driver.
 * @details Frees outstanding jobs and sessions, then finalizes and unloads the
 * device libraries. Calling shutdown again succeeds without further work.
 * @return @ref QDMI_SUCCESS if the driver was shut down successfully.
 * @return @ref QDMI_ERROR_FATAL if an unexpected error occurred.
 */
int QDMI_driver_shutdown();

#ifdef __cplusplus
} // extern "C"
#endif

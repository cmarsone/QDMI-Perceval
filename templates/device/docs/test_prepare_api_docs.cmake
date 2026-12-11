# Copyright (c) 2024 - 2026 QDMI Maintainers
# All rights reserved.
#
# Licensed under the Apache License v2.0 with LLVM Exceptions (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
# https://llvm.org/LICENSE.txt
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS, WITHOUT
# WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied. See the
# License for the specific language governing permissions and limitations under
# the License.
#
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

include("${CMAKE_CURRENT_LIST_DIR}/prepare_api_docs.cmake")

set(input
    [=[
#include "pcvl_qdmi/device.h"
/**
 * Query with @ref
 * QDMI_device_query_device_property "client property query".
 * Preserve the native @ref PCVL_QDMI_device_session_query_device_property.
 * Compare \ref QDMI_job_get_results and @ref QDMI_job_set_parameter.
 */
int PCVL_QDMI_device_job_submit(PCVL_QDMI_Device_Job job);
/// Use @ref
/// QDMI_device_query_operation_property through @ref client_interface
/// "client interface" and @ref client_job_interface.
/// Also @ref QDMI_session_set_parameter and @ref QDMI_device_query_site_property.
/// A Client @ref QDMI_Device is distinct from a Device session.
// @ref QDMI_job_set_parameter is an ordinary comment, not documentation.
const char *literal = "@ref QDMI_job_get_results";
const char *slashes = "/// @ref QDMI_job_set_parameter";
]=])

pcvl_prepare_api_doc_content("${input}" actual)
foreach(
  unchanged
  "#include \"pcvl_qdmi/device.h\""
  "int PCVL_QDMI_device_job_submit(PCVL_QDMI_Device_Job job);"
  "@ref PCVL_QDMI_device_session_query_device_property"
  "// @ref QDMI_job_set_parameter is an ordinary comment"
  "const char *literal = \"@ref QDMI_job_get_results\";"
  "const char *slashes = \"/// @ref QDMI_job_set_parameter\";")
  string(FIND "${actual}" "${unchanged}" found)
  if(found EQUAL -1)
    message(FATAL_ERROR "Documentation preparation changed: ${unchanged}")
  endif()
endforeach()

set(client_source
    "https://github.com/Munich-Quantum-Software-Stack/QDMI/blob/a980004460f8dc2cbadc4c745333ecf45ac99cc2/include/qdmi/client.h"
)
foreach(
  line
  42
  97
  284
  481
  535
  623
  630
  830
  1212)
  string(FIND "${actual}" "${client_source}#L${line}" found)
  if(found EQUAL -1)
    message(FATAL_ERROR "Missing upstream Client reference at line ${line}")
  endif()
endforeach()
foreach(label "client property query" "client interface")
  string(FIND "${actual}" "[${label}](${client_source}" found)
  if(found EQUAL -1)
    message(FATAL_ERROR "Lost an authored display label: ${label}")
  endif()
endforeach()

pcvl_prepare_api_doc_content("${actual}" repeated)
if(NOT repeated STREQUAL actual)
  message(FATAL_ERROR "Documentation preparation must be idempotent")
endif()

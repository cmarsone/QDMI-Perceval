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

# These inputs are deliberately not executable experiments. Every process is
# forced into preflight-only mode before the driver can load any device.
if(NOT DEFINED CLOUD_EXECUTABLE OR NOT DEFINED PREFLIGHT_DIRECTORY)
  message(FATAL_ERROR "Missing cloud preflight test configuration")
endif()
file(MAKE_DIRECTORY "${PREFLIGHT_DIRECTORY}")
set(valid_payload "${PREFLIGHT_DIRECTORY}/payload.json")
set(valid_profile "${PREFLIGHT_DIRECTORY}/profile.json")
set(invalid_payload "${PREFLIGHT_DIRECTORY}/invalid.json")
set(missing_experiment "${PREFLIGHT_DIRECTORY}/missing-experiment.json")
set(conflicting_platform "${PREFLIGHT_DIRECTORY}/platform.json")
set(invalid_profile "${PREFLIGHT_DIRECTORY}/invalid-profile.json")
set(large_profile "${PREFLIGHT_DIRECTORY}/large-profile.json")
file(WRITE "${valid_payload}" [=[{"pcvl_version":"1.1.0","payload":{"command":"sample_count","experiment":":PCVL:preflight-only","max_shots":10,"max_samples":2}}]=])
file(WRITE "${valid_profile}" [=[{"version":1,"encoding":"dual_rail","mode_count":2,"qubits":[{"index":0,"modes":[0,1]}],"operations":[]}]=])
file(WRITE "${invalid_payload}" "not-json")
file(WRITE "${missing_experiment}" [=[{"pcvl_version":"1.1.0","payload":{"command":"sample_count"}}]=])
file(WRITE "${conflicting_platform}" [=[{"pcvl_version":"1.1.0","platform_name":"other","payload":{"command":"samples","experiment":"preflight-only"}}]=])
file(WRITE "${invalid_profile}" "{}")
string(REPEAT " " 16777217 oversized)
file(WRITE "${large_profile}" "${oversized}")
unset(oversized)

set(common_environment
    "PCVL_RUN_CLOUD_TEST=1"
    "PCVL_CLOUD_PREFLIGHT_ONLY=1"
    "PCVL_BASE_URL=https://example.invalid"
    "PCVL_TOKEN=preflight-token-must-not-be-printed"
    "PCVL_PLATFORM_NAME=sim:preflight"
    "PCVL_PAYLOAD_FILE=${valid_payload}"
    "PCVL_PROFILE_FILE=${valid_profile}"
    "PCVL_EXPECT_STANDARD_RESULTS=1"
    "PCVL_CLOUD_TIMEOUT_SECONDS=1")

function(check_case name expected)
  execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env ${common_environment} ${ARGN}
            "${CLOUD_EXECUTABLE}"
    WORKING_DIRECTORY "${PREFLIGHT_DIRECTORY}"
    RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE error
    TIMEOUT 10)
  if(NOT "${status}" STREQUAL "${expected}")
    # Do not print captured output: a regression must not expose the token.
    message(FATAL_ERROR "Cloud preflight case ${name}: expected ${expected}, got ${status}")
  endif()
  foreach(secret IN ITEMS "preflight-token-must-not-be-printed" "https://example.invalid")
    string(FIND "${output}${error}" "${secret}" found)
    if(NOT found EQUAL -1)
      message(FATAL_ERROR "Cloud preflight case ${name} printed a private setting")
    endif()
  endforeach()
  if("${expected}" STREQUAL "0")
    string(FIND "${output}" "no driver or network operation" stopped)
    if(stopped EQUAL -1)
      message(FATAL_ERROR "Cloud preflight did not confirm its offline stopping point")
    endif()
  endif()
endfunction()

check_case(disabled 77 "PCVL_RUN_CLOUD_TEST=0")
check_case(missing_connection 77 "PCVL_TOKEN=")
check_case(valid 0)
check_case(valid_without_standard_profile 0 "PCVL_EXPECT_STANDARD_RESULTS=0" "PCVL_PROFILE_FILE=")
check_case(malformed_payload 1 "PCVL_PAYLOAD_FILE=${invalid_payload}")
check_case(missing_experiment 1 "PCVL_PAYLOAD_FILE=${missing_experiment}")
check_case(conflicting_platform 1 "PCVL_PAYLOAD_FILE=${conflicting_platform}")
check_case(invalid_profile 1 "PCVL_PROFILE_FILE=${invalid_profile}")
check_case(oversized_profile 1 "PCVL_PROFILE_FILE=${large_profile}")
check_case(missing_profile 1 "PCVL_PROFILE_FILE=")
check_case(invalid_url 1 "PCVL_BASE_URL=https://")
check_case(userinfo_url 1 "PCVL_BASE_URL=https://user:secret@example.invalid")
check_case(zero_timeout 1 "PCVL_CLOUD_TIMEOUT_SECONDS=0")
check_case(excessive_timeout 1 "PCVL_CLOUD_TIMEOUT_SECONDS=3601")
check_case(invalid_boolean 1 "PCVL_EXPECT_STANDARD_RESULTS=2")
message(STATUS "All 15 cloud guard/preflight cases passed without loading the driver")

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

include(FetchContent)
include(CMakeDependentOption)
set(FETCH_PACKAGES "")

if(TARGET qdmi::qdmi)
  message(STATUS "[qdmi-perceval] Reusing the parent-provided QDMI target")
else()
  # This 1.4.1-dev revision is the API baseline used by the adapter. Do not
  # silently replace it with an installed release or a moving develop branch.
  set(PCVL_QDMI_SOURCE_URL
      "https://github.com/Munich-Quantum-Software-Stack/QDMI/archive/a980004460f8dc2cbadc4c745333ecf45ac99cc2.tar.gz"
      CACHE STRING "Explicit QDMI source archive override")
  set(PCVL_QDMI_SOURCE_SHA256
      "dd3c2960008021b8be9bac36773ec359b0218494704988a5119c4e2c5ab8857a"
      CACHE STRING "SHA256 of the explicitly selected QDMI source archive")
  if(NOT PCVL_QDMI_SOURCE_URL OR NOT PCVL_QDMI_SOURCE_SHA256)
    message(FATAL_ERROR "QDMI source archive and SHA256 must both be provided")
  endif()
  set(INSTALL_QDMI OFF)
  set(BUILD_QDMI_TESTS OFF)
  set(BUILD_QDMI_DOCS OFF)
  set(BUILD_QDMI_EXAMPLES OFF)
  set(BUILD_QDMI_TEMPLATES OFF)
  function(pcvl_declare_pinned_qdmi)
    # Even a caller's global ALWAYS setting must not introduce an implicit,
    # potentially ABI-incompatible find_package for this dependency.
    set(FETCHCONTENT_TRY_FIND_PACKAGE_MODE NEVER)
    FetchContent_Declare(
      qdmi
      URL "${PCVL_QDMI_SOURCE_URL}"
      URL_HASH "SHA256=${PCVL_QDMI_SOURCE_SHA256}")
  endfunction()
  pcvl_declare_pinned_qdmi()
  list(APPEND FETCH_PACKAGES qdmi)
endif()

if(NOT TARGET nlohmann_json::nlohmann_json)
  find_package(nlohmann_json 3.12.0 EXACT CONFIG QUIET)
  if(NOT nlohmann_json_FOUND)
    set(JSON_BuildTests OFF)
    set(JSON_Install OFF)
    FetchContent_Declare(
      nlohmann_json
      URL https://github.com/nlohmann/json/archive/refs/tags/v3.12.0.tar.gz
      URL_HASH
        SHA256=4b92eb0c06d10683f7447ce9406cb97cd4b453be18d7279320f7b2f025c10187
    )
    list(APPEND FETCH_PACKAGES nlohmann_json)
  endif()
endif()

if(BUILD_QDMI_PERCEVAL_TESTS)
  set(gtest_force_shared_crt
      ON
      CACHE BOOL "" FORCE)
  set(GTEST_VERSION
      1.17.0
      CACHE STRING "Google Test version")
  set(GTEST_URL
      https://github.com/google/googletest/archive/refs/tags/v${GTEST_VERSION}.tar.gz
  )
  FetchContent_Declare(googletest URL ${GTEST_URL} FIND_PACKAGE_ARGS
                                      ${GTEST_VERSION} NAMES GTest)
  list(APPEND FETCH_PACKAGES googletest)
endif()

if(BUILD_QDMI_PERCEVAL_DOCS)
  set(CMAKE_POLICY_DEFAULT_CMP0116
      NEW
      CACHE STRING
            "Set the default CMP0116 policy to NEW for documentation builds")
  set(DOXYGEN_VERSION
      1.15.0
      CACHE STRING "Doxygen version")
  set(DOXYGEN_REV
      "7cca38ba5185457e6d9495bf963d4cdeacebc25a"
      CACHE STRING "Doxygen identifier (tag, branch or commit hash)")
  FetchContent_Declare(
    Doxygen
    GIT_REPOSITORY https://github.com/doxygen/doxygen.git
    GIT_TAG ${DOXYGEN_REV}
    FIND_PACKAGE_ARGS ${DOXYGEN_VERSION})
  list(APPEND FETCH_PACKAGES Doxygen)

  set(DOXYGEN_AWESOME_VERSION
      2.4.1
      CACHE STRING "Doxygen Awesome version")
  set(DOXYGEN_AWESOME_REV
      "1f3620084ff75734ed192101acf40e9dff01d848"
      CACHE STRING "Doxygen Awesome identifier (tag, branch or commit hash)")
  FetchContent_Declare(
    doxygen-awesome-css
    GIT_REPOSITORY https://github.com/jothepro/doxygen-awesome-css.git
    GIT_TAG ${DOXYGEN_AWESOME_REV}
    FIND_PACKAGE_ARGS ${DOXYGEN_AWESOME_VERSION})
  list(APPEND FETCH_PACKAGES doxygen-awesome-css)
endif()

# Make all declared dependencies available.
FetchContent_MakeAvailable(${FETCH_PACKAGES})

get_target_property(PCVL_QDMI_API_VERSION qdmi::qdmi VERSION)
if(PCVL_QDMI_API_VERSION VERSION_LESS 1.4.1 OR
   NOT PCVL_QDMI_API_VERSION VERSION_LESS 1.5)
  message(FATAL_ERROR
    "Perceval requires the QDMI 1.4.1 API baseline, got ${PCVL_QDMI_API_VERSION}. Use a fresh build directory or update the QDMI source override.")
endif()

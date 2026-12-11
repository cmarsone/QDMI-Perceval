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

# ------------------------------------------------------------------------------
# Non-Functional Tests
# ------------------------------------------------------------------------------

if(BUILD_QDMI_PERCEVAL_TESTS)
  generate_device_defs_executable(${QDMI_PREFIX} TARGET ${QDMI_TARGET_NAME})

  # ------------------------------------------------------------------------------
  # Functional Tests
  # ------------------------------------------------------------------------------

  set(QDMI_TEST_TARGET_NAME "${QDMI_TARGET_NAME}-test")

  find_package(CURL 7.62 REQUIRED)
  find_package(ZLIB REQUIRED)

  # Compile the protocol compatibility helper with simulated curl calls in an
  # isolated executable. This never changes the shared library's public ABI.
  add_executable(qdmi-perceval-runtime-test test_runtime_compat.cpp)
  target_compile_features(qdmi-perceval-runtime-test PRIVATE cxx_std_20)
  target_link_libraries(qdmi-perceval-runtime-test
                        PRIVATE GTest::gtest_main CURL::libcurl
                                qdmi::qdmi_project_warnings)
  gtest_discover_tests(qdmi-perceval-runtime-test
                       WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
                       PROPERTIES LABELS "offline;runtime"
                       DISCOVERY_TIMEOUT 60)

  # Compile a private copy so the fake runtime hook never becomes public ABI.
  # The symbol-definition executable above continues to link the production library.
  add_library(${QDMI_TARGET_NAME}-test-implementation STATIC
              ${PROJECT_SOURCE_DIR}/src/perceval_device.cpp
              ${PROJECT_SOURCE_DIR}/src/photonic_model.cpp
              ${PROJECT_SOURCE_DIR}/src/result_conversion.cpp
              ${PROJECT_SOURCE_DIR}/src/runtime.cpp)
  get_target_property(qdmi_library_VERSION qdmi::qdmi VERSION)
  target_compile_definitions(
    ${QDMI_TARGET_NAME}-test-implementation
    PUBLIC PCVL_QDMI_TESTING PCVL_QDMI_STATIC_DEFINE
    PRIVATE QDMI_VERSION="${qdmi_library_VERSION}"
            PCVL_QDMI_DEVICE_VERSION="${PROJECT_VERSION}")
  target_compile_features(${QDMI_TARGET_NAME}-test-implementation PUBLIC cxx_std_20)
  target_include_directories(
    ${QDMI_TARGET_NAME}-test-implementation
    PUBLIC ${PROJECT_SOURCE_DIR}/src
           $<TARGET_PROPERTY:${QDMI_TARGET_NAME},INTERFACE_INCLUDE_DIRECTORIES>)
  target_link_libraries(
    ${QDMI_TARGET_NAME}-test-implementation
    PRIVATE qdmi::qdmi CURL::libcurl ZLIB::ZLIB nlohmann_json::nlohmann_json
            qdmi::qdmi_project_warnings)
  if(ENABLE_COVERAGE)
    target_link_libraries(${QDMI_TARGET_NAME}-test-implementation
                          PRIVATE qdmi::qdmi_coverage_flags)
  endif()

  add_executable(${QDMI_TEST_TARGET_NAME} test_perceval_device.cpp
                 test_photonic_device.cpp test_result_conversion.cpp)
  target_link_libraries(
    ${QDMI_TEST_TARGET_NAME}
    PRIVATE GTest::gtest_main ${QDMI_TARGET_NAME}-test-implementation
            nlohmann_json::nlohmann_json ZLIB::ZLIB qdmi::qdmi_project_warnings)
  qdmi_add_device_conformance_tests(${QDMI_TEST_TARGET_NAME} ${QDMI_PREFIX})
  add_dependencies(${QDMI_TEST_TARGET_NAME} qdmi_test_pcvl_device_defs)

  gtest_discover_tests(
    ${QDMI_TEST_TARGET_NAME}
    WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
    PROPERTIES VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
               DISCOVERY_TIMEOUT 60)
endif()

include(driver_tests.cmake)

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

# The driver is optional in a standalone device source distribution. A source
# checkout supplies it even with the generic example builds disabled.
if(BUILD_QDMI_PERCEVAL_TESTS AND TARGET qdmi::example_driver)
  find_package(CURL 7.62 REQUIRED)
  find_package(ZLIB REQUIRED)

  # This DSO has the real device entry points and a test-only runtime hook.
  # The client executable links only the driver; it must load this DSO normally.
  add_library(qdmi-perceval-driver-test-device SHARED
              ${PROJECT_SOURCE_DIR}/src/perceval_device.cpp
              ${PROJECT_SOURCE_DIR}/src/photonic_model.cpp
              ${PROJECT_SOURCE_DIR}/src/result_conversion.cpp
              ${PROJECT_SOURCE_DIR}/src/runtime.cpp
              driver_test_device.cpp)
  get_target_property(PCVL_DRIVER_QDMI_VERSION qdmi::qdmi VERSION)
  target_compile_features(qdmi-perceval-driver-test-device PRIVATE cxx_std_20)
  target_compile_definitions(
    qdmi-perceval-driver-test-device
    PRIVATE PCVL_QDMI_TESTING PCVL_QDMI_device_EXPORTS
            QDMI_VERSION="${PCVL_DRIVER_QDMI_VERSION}"
            PCVL_QDMI_DEVICE_VERSION="${PROJECT_VERSION}")
  target_include_directories(
    qdmi-perceval-driver-test-device
    PRIVATE ${PROJECT_SOURCE_DIR}/src
            $<TARGET_PROPERTY:${QDMI_TARGET_NAME},INTERFACE_INCLUDE_DIRECTORIES>)
  target_link_libraries(
    qdmi-perceval-driver-test-device
    PRIVATE CURL::libcurl ZLIB::ZLIB nlohmann_json::nlohmann_json
            qdmi::qdmi_project_warnings)
  set_target_properties(
    qdmi-perceval-driver-test-device
    PROPERTIES CXX_VISIBILITY_PRESET hidden CXX_VISIBILITY_INLINES_HIDDEN 1)

  add_executable(qdmi-perceval-driver-test test_driver_perceval.cpp)
  target_compile_features(qdmi-perceval-driver-test PRIVATE cxx_std_20)
  target_include_directories(qdmi-perceval-driver-test
                             PRIVATE ${PROJECT_SOURCE_DIR}/src)
  target_compile_definitions(
    qdmi-perceval-driver-test
    PRIVATE PCVL_TEST_DEVICE_PATH="$<TARGET_FILE:qdmi-perceval-driver-test-device>")
  target_link_libraries(
    qdmi-perceval-driver-test
    PRIVATE qdmi::qdmi qdmi::example_driver GTest::gtest_main
            nlohmann_json::nlohmann_json qdmi::qdmi_project_warnings
            ${CMAKE_DL_LIBS})
  add_dependencies(qdmi-perceval-driver-test qdmi-perceval-driver-test-device)
  if(TARGET cxx_device)
    target_compile_definitions(
      qdmi-perceval-driver-test
      PRIVATE CXX_TEST_DEVICE_PATH="$<TARGET_FILE:cxx_device>")
    add_dependencies(qdmi-perceval-driver-test cxx_device)
  endif()
  if(ENABLE_COVERAGE)
    target_link_libraries(qdmi-perceval-driver-test-device
                          PRIVATE qdmi::qdmi_coverage_flags)
  endif()
  gtest_discover_tests(
    qdmi-perceval-driver-test
    WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
    PROPERTIES LABELS "offline;driver"
    DISCOVERY_TIMEOUT 60)
elseif(BUILD_QDMI_PERCEVAL_TESTS)
  message(STATUS "Skipping driver integration tests: this fork's driver sources are unavailable")
endif()

if(BUILD_QDMI_PERCEVAL_CLOUD_TESTS)
  if(NOT TARGET qdmi::example_driver)
    message(FATAL_ERROR "Perceval cloud tests require this fork's QDMI driver")
  endif()
  find_package(CURL 7.62 REQUIRED)
  add_executable(qdmi-perceval-cloud-test test_perceval_cloud.cpp
                 ${PROJECT_SOURCE_DIR}/src/photonic_model.cpp)
  target_compile_features(qdmi-perceval-cloud-test PRIVATE cxx_std_20)
  target_include_directories(qdmi-perceval-cloud-test
                             PRIVATE ${PROJECT_SOURCE_DIR}/src)
  target_compile_definitions(
    qdmi-perceval-cloud-test
    PRIVATE PCVL_CLOUD_DEVICE_PATH="$<TARGET_FILE:${QDMI_TARGET_NAME}>")
  target_link_libraries(
    qdmi-perceval-cloud-test
    PRIVATE qdmi::qdmi qdmi::example_driver CURL::libcurl nlohmann_json::nlohmann_json
            qdmi::qdmi_project_warnings)
  add_dependencies(qdmi-perceval-cloud-test ${QDMI_TARGET_NAME})
  add_test(NAME PercevalCloud COMMAND qdmi-perceval-cloud-test)
  set_tests_properties(
    PercevalCloud
    PROPERTIES LABELS cloud SKIP_RETURN_CODE 77 TIMEOUT 3780
               WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
  add_test(
    NAME PercevalCloudPreflight
    COMMAND ${CMAKE_COMMAND}
            -DCLOUD_EXECUTABLE=$<TARGET_FILE:qdmi-perceval-cloud-test>
            -DPREFLIGHT_DIRECTORY=${CMAKE_CURRENT_BINARY_DIR}/cloud-preflight
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cloud_preflight.cmake)
  set_tests_properties(PercevalCloudPreflight PROPERTIES LABELS offline
                                                        TIMEOUT 60)
endif()

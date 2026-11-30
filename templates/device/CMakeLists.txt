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

cmake_minimum_required(VERSION 3.24...4.2)

project(
  qdmi-perceval
  LANGUAGES C CXX
  VERSION 0.1.0
  DESCRIPTION "QDMI Perceval device implementation")

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE
      Release
      CACHE STRING "Choose the type of build." FORCE)
  set_property(CACHE CMAKE_BUILD_TYPE PROPERTY STRINGS "Debug" "Release"
                                               "MinSizeRel" "RelWithDebInfo")
endif()

option(USE_INSTALLED_QDMI_PERCEVAL
       "Use an installed version of the QDMI Perceval device to build tests"
       OFF)

if(USE_INSTALLED_QDMI_PERCEVAL)
  find_package(qdmi-perceval REQUIRED ${PROJECT_VERSION})
endif()

# Generate compile_commands.json to make it easier to work with clang based
# tools
set(CMAKE_EXPORT_COMPILE_COMMANDS
    ON
    CACHE BOOL "Export compile commands" FORCE)

set(CMAKE_VERIFY_INTERFACE_HEADER_SETS
    ON
    CACHE BOOL "Verify interface header sets" FORCE)

set(QDMI_PREFIX "PCVL")

option(BUILD_QDMI_PERCEVAL_TESTS "Build tests for the QDMI Perceval device"
       ${PROJECT_IS_TOP_LEVEL})
option(BUILD_QDMI_PERCEVAL_DOCS "Build documentation for the QDMI Perceval device"
       OFF)
option(BUILD_QDMI_PERCEVAL_EXAMPLES
       "Build example programs for the QDMI Perceval device"
       ${PROJECT_IS_TOP_LEVEL})
option(BUILD_QDMI_PERCEVAL_CLOUD_TESTS
       "Build the explicitly opt-in Perceval cloud integration test" OFF)

# Manage external dependencies
include(cmake/ExternalDependencies.cmake)

# Set target name
set(QDMI_TARGET_NAME "qdmi-perceval")

# Add the main library code
if(NOT USE_INSTALLED_QDMI_PERCEVAL)
  add_subdirectory(src)
endif()

# Add the documentation
if(BUILD_QDMI_PERCEVAL_DOCS)
  add_subdirectory(docs)
endif()

if(BUILD_QDMI_PERCEVAL_EXAMPLES)
  add_subdirectory(examples)
endif()

# Driver integration needs this fork's driver implementation. It is available
# in a repository checkout even when the generic QDMI examples are disabled.
if((BUILD_QDMI_PERCEVAL_TESTS OR BUILD_QDMI_PERCEVAL_CLOUD_TESTS)
   AND NOT TARGET qdmi::example_driver)
  get_filename_component(PCVL_DRIVER_SOURCE_DIR
                         "${CMAKE_CURRENT_SOURCE_DIR}/../../examples/driver"
                         ABSOLUTE)
  if(EXISTS "${PCVL_DRIVER_SOURCE_DIR}/qdmi_example_driver.cpp")
    add_subdirectory("${PCVL_DRIVER_SOURCE_DIR}"
                     "${CMAKE_CURRENT_BINARY_DIR}/example-driver")
  elseif(BUILD_QDMI_PERCEVAL_CLOUD_TESTS)
    message(FATAL_ERROR "The cloud test requires this repository's QDMI driver")
  endif()
endif()

# Add the tests. The cloud executable does not require GoogleTest.
if(BUILD_QDMI_PERCEVAL_TESTS OR BUILD_QDMI_PERCEVAL_CLOUD_TESTS)
  enable_testing()
  if(BUILD_QDMI_PERCEVAL_TESTS)
    include(GoogleTest)
  endif()
  add_subdirectory(test)
endif()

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

include(GNUInstallDirs)

find_package(CURL 7.62 REQUIRED)
find_package(ZLIB REQUIRED)

# Generate QDMI headers with the specified prefix
generate_prefixed_qdmi_headers(${QDMI_PREFIX})

file(GLOB_RECURSE PUBLIC_HEADER_FILES "${CMAKE_CURRENT_BINARY_DIR}/include/*.h")

add_library(${QDMI_TARGET_NAME} SHARED)
add_library(qdmi-perceval::qdmi-perceval ALIAS ${QDMI_TARGET_NAME})
target_compile_features(${QDMI_TARGET_NAME} PRIVATE cxx_std_20)
target_compile_definitions(
  ${QDMI_TARGET_NAME}
  PRIVATE QDMI_VERSION="${PCVL_QDMI_API_VERSION}"
          ${QDMI_PREFIX}_QDMI_DEVICE_VERSION="${PROJECT_VERSION}"
          ${QDMI_PREFIX}_QDMI_device_EXPORTS)
set_target_properties(${QDMI_TARGET_NAME} PROPERTIES CXX_VISIBILITY_PRESET hidden
                                                   CXX_VISIBILITY_INLINES_HIDDEN 1)
if(APPLE)
  set_target_properties(${QDMI_TARGET_NAME} PROPERTIES INSTALL_RPATH "@loader_path")
elseif(UNIX)
  set_target_properties(${QDMI_TARGET_NAME} PROPERTIES INSTALL_RPATH "$ORIGIN")
endif()
target_sources(${QDMI_TARGET_NAME} PRIVATE perceval_device.cpp photonic_model.cpp
                                            result_conversion.cpp runtime.cpp
                                            photonic_model.hpp result_conversion.hpp
                                            runtime.hpp)

target_sources(
  ${QDMI_TARGET_NAME}
  PUBLIC FILE_SET
         public_headers
         TYPE
         HEADERS
         BASE_DIRS
         ${CMAKE_CURRENT_BINARY_DIR}/include
         FILES
         ${PUBLIC_HEADER_FILES})

target_link_libraries(
  ${QDMI_TARGET_NAME} PRIVATE CURL::libcurl ZLIB::ZLIB nlohmann_json::nlohmann_json
                              qdmi::qdmi_project_warnings)

option(ENABLE_COVERAGE "Enable coverage reporting" OFF)
if(ENABLE_COVERAGE)
  target_link_libraries(${QDMI_TARGET_NAME} PRIVATE qdmi::qdmi_coverage_flags)
endif()

# Generate the catalogue beside the device for every build configuration. The
# relative library filename keeps the build tree and installation relocatable.
set(PCVL_QDMI_DEVICE_ID "perceval.default")
set(PCVL_QDMI_MANIFEST_NAME "qdmi-perceval.qdmi.json")
set(PCVL_QDMI_MANIFEST
    "$<TARGET_FILE_DIR:${QDMI_TARGET_NAME}>/${PCVL_QDMI_MANIFEST_NAME}")
configure_qdmi_device_target(TARGET ${QDMI_TARGET_NAME} ID
                             "${PCVL_QDMI_DEVICE_ID}" PREFIX ${QDMI_PREFIX})
configure_file(
  "${PROJECT_SOURCE_DIR}/cmake/${PCVL_QDMI_MANIFEST_NAME}.in"
  "${CMAKE_CURRENT_BINARY_DIR}/${PCVL_QDMI_MANIFEST_NAME}.in" @ONLY)
file(
  GENERATE
  OUTPUT "${PCVL_QDMI_MANIFEST}"
  INPUT "${CMAKE_CURRENT_BINARY_DIR}/${PCVL_QDMI_MANIFEST_NAME}.in")
set_target_properties(
  ${QDMI_TARGET_NAME} PROPERTIES QDMI_MANIFEST_NAME
                                 "${PCVL_QDMI_MANIFEST_NAME}")
set_property(
  TARGET ${QDMI_TARGET_NAME}
  APPEND
  PROPERTY EXPORT_PROPERTIES QDMI_MANIFEST_NAME)
if(WIN32)
  set(PCVL_QDMI_MANIFEST_INSTALL_DIR "${CMAKE_INSTALL_BINDIR}")
else()
  set(PCVL_QDMI_MANIFEST_INSTALL_DIR "${CMAKE_INSTALL_LIBDIR}")
endif()
install(
  FILES "${PCVL_QDMI_MANIFEST}"
  DESTINATION "${PCVL_QDMI_MANIFEST_INSTALL_DIR}"
  COMPONENT ${QDMI_TARGET_NAME}_Runtime)

set(${QDMI_PREFIX}_QDMI_CONFIG_INSTALL_DIR
    "${CMAKE_INSTALL_DATADIR}/cmake/${QDMI_TARGET_NAME}"
    CACHE INTERNAL "Config install directory")

include(CMakePackageConfigHelpers)
configure_package_config_file(
  "${PROJECT_SOURCE_DIR}/cmake/${QDMI_TARGET_NAME}-config.cmake.in"
  "${CMAKE_CURRENT_BINARY_DIR}/${QDMI_TARGET_NAME}-config.cmake"
  INSTALL_DESTINATION ${${QDMI_PREFIX}_QDMI_CONFIG_INSTALL_DIR}
  NO_SET_AND_CHECK_MACRO)
write_basic_package_version_file(
  "${QDMI_TARGET_NAME}-config-version.cmake"
  VERSION ${PROJECT_VERSION}
  COMPATIBILITY SameMinorVersion)

install(
  FILES "${CMAKE_CURRENT_BINARY_DIR}/${QDMI_TARGET_NAME}-config.cmake"
        "${CMAKE_CURRENT_BINARY_DIR}/${QDMI_TARGET_NAME}-config-version.cmake"
  DESTINATION ${${QDMI_PREFIX}_QDMI_CONFIG_INSTALL_DIR}
  COMPONENT ${QDMI_TARGET_NAME}_Development)

install(
  TARGETS ${QDMI_TARGET_NAME}
  EXPORT ${QDMI_TARGET_NAME}-targets
  RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
          COMPONENT ${QDMI_TARGET_NAME}_Runtime
  LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
          COMPONENT ${QDMI_TARGET_NAME}_Runtime
          NAMELINK_COMPONENT ${QDMI_TARGET_NAME}_Development
  ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
          COMPONENT ${QDMI_TARGET_NAME}_Development
          FILE_SET public_headers
          DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
          COMPONENT ${QDMI_TARGET_NAME}_Development)

install(
  EXPORT ${QDMI_TARGET_NAME}-targets
  FILE ${QDMI_TARGET_NAME}-targets.cmake
  NAMESPACE qdmi-perceval::
  DESTINATION ${${QDMI_PREFIX}_QDMI_CONFIG_INSTALL_DIR}
  COMPONENT ${QDMI_TARGET_NAME}_Development)

# The prefixed QDMI headers retain the upstream Apache/LLVM license. This
# project's LICENSE is identical to the pinned QDMI baseline's LICENSE.
set(PCVL_QDMI_LICENSE_FILE "${PROJECT_SOURCE_DIR}/LICENSE" CACHE FILEPATH
    "License file for the explicitly selected QDMI source")
install(
  FILES "${PCVL_QDMI_LICENSE_FILE}"
  DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/${QDMI_TARGET_NAME}"
  RENAME QDMI-LICENSE.txt
  COMPONENT ${QDMI_TARGET_NAME}_Runtime)

# Include the MIT notice in binary distributions even when JSON was provided by
# an installed header-only package instead of FetchContent. An explicitly
# substituted JSON source may provide its corresponding notice via this path.
set(PCVL_JSON_LICENSE_FILE "" CACHE FILEPATH
    "Explicit license file for a parent-provided nlohmann_json target")
if(PCVL_JSON_LICENSE_FILE)
  set(_pcvl_json_license "${PCVL_JSON_LICENSE_FILE}")
else()
  set(_pcvl_json_license "${CMAKE_CURRENT_BINARY_DIR}/nlohmann-json-LICENSE.txt")
  file(WRITE "${_pcvl_json_license}" [=[MIT License

Copyright (c) 2013-2025 Niels Lohmann

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
]=])
endif()
install(
  FILES "${_pcvl_json_license}"
  DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/${QDMI_TARGET_NAME}"
  RENAME nlohmann-json-LICENSE.txt
  COMPONENT ${QDMI_TARGET_NAME}_Runtime)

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

# QDMI shares its type/constant documentation between the Client and Device
# interfaces. The Device-only headers therefore refer to real Client symbols
# that are intentionally not declared or exported by the Perceval device.
# Rewrite those references only in Doxygen input copies, using source links to
# the immutable QDMI API baseline. Installed/generated API headers are
# untouched.
function(pcvl_rewrite_client_doc_references input output_variable)
  set(content "${input}")
  set(client_source
      "https://github.com/Munich-Quantum-Software-Stack/QDMI/blob/a980004460f8dc2cbadc4c745333ecf45ac99cc2/include/qdmi/client.h"
  )
  set(references
      "client_interface|42|QDMI Client Interface"
      "client_job_interface|630|QDMI Client Job Interface"
      "QDMI_Device|97|QDMI_Device"
      "QDMI_session_set_parameter|284|QDMI_session_set_parameter"
      "QDMI_device_query_device_property|481|QDMI_device_query_device_property"
      "QDMI_device_query_site_property|535|QDMI_device_query_site_property"
      "QDMI_device_query_operation_property|623|QDMI_device_query_operation_property"
      "QDMI_job_set_parameter|830|QDMI_job_set_parameter"
      "QDMI_job_get_results|1212|QDMI_job_get_results")
  foreach(reference IN LISTS references)
    string(REPLACE "|" ";" fields "${reference}")
    list(GET fields 0 symbol)
    list(GET fields 1 line)
    list(GET fields 2 default_label)
    set(url "${client_source}#L${line}")
    # A reference and its optional display label may span '*' or '///' lines.
    set(command "[@\\]ref[ \t\r\n*/]+${symbol}")
    string(REGEX REPLACE "${command}[ \t\r\n*/]+\"([^\"]*)\"" "[\\1](${url})"
                         content "${content}")
    string(REGEX REPLACE "${command}([^a-zA-Z0-9_]|$)"
                         "[${default_label}](${url})\\1" content "${content}")
  endforeach()
  set(${output_variable}
      "${content}"
      PARENT_SCOPE)
endfunction()

function(pcvl_prepare_api_doc_content input output_variable)
  set(remaining "${input}")
  set(content "")
  # These public C headers use line-start /** ... */ and /// documentation. Keep
  # declarations, preprocessor directives, strings, and ordinary comments
  # verbatim rather than applying symbol replacements to the whole header.
  set(doc_comment
      "(^|\n)[ \t]*(/\\*\\*([^*]|\\*+[^*/])*\\*+/|///[^\n]*(\n[ \t]*///[^\n]*)*)"
  )
  while(remaining MATCHES "${doc_comment}")
    set(block "${CMAKE_MATCH_0}")
    string(FIND "${remaining}" "${block}" offset)
    string(SUBSTRING "${remaining}" 0 ${offset} preceding)
    string(LENGTH "${block}" block_length)
    math(EXPR consumed "${offset} + ${block_length}")
    string(SUBSTRING "${remaining}" ${consumed} -1 remaining)
    pcvl_rewrite_client_doc_references("${block}" rewritten)
    string(APPEND content "${preceding}${rewritten}")
  endwhile()
  string(APPEND content "${remaining}")
  set(${output_variable}
      "${content}"
      PARENT_SCOPE)
endfunction()

function(pcvl_prepare_api_docs input_directory output_directory)
  get_filename_component(input_absolute "${input_directory}" ABSOLUTE)
  get_filename_component(output_absolute "${output_directory}" ABSOLUTE)
  if(input_absolute STREQUAL output_absolute)
    message(FATAL_ERROR "Documentation copies must not overwrite API headers")
  endif()
  file(MAKE_DIRECTORY "${output_directory}")
  foreach(header constants.h device.h export.h types.h)
    file(READ "${input_directory}/${header}" original)
    pcvl_prepare_api_doc_content("${original}" documentation)
    file(WRITE "${output_directory}/${header}" "${documentation}")
  endforeach()
endfunction()

if(CMAKE_SCRIPT_MODE_FILE STREQUAL CMAKE_CURRENT_LIST_FILE)
  if(NOT DEFINED INPUT_DIRECTORY OR NOT DEFINED OUTPUT_DIRECTORY)
    message(FATAL_ERROR "INPUT_DIRECTORY and OUTPUT_DIRECTORY are required")
  endif()
  pcvl_prepare_api_docs("${INPUT_DIRECTORY}" "${OUTPUT_DIRECTORY}")
endif()

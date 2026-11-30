# Copyright (c) 2024 - 2025 Munich Quantum Software Stack Project
# All rights reserved.
#
# Licensed under the Apache License v2.0 with LLVM Exceptions (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
# https://github.com/Munich-Quantum-Software-Stack/QDMI/blob/develop/LICENSE.md
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS, WITHOUT
# WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied. See the
# License for the specific language governing permissions and limitations under
# the License.
#
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# This fork ships a concrete PCVL backend, not a substitutable MY skeleton.
option(QDMI_GENERATE_TEMPLATE "Unsupported in this fork; use the Perceval backend directly" OFF)
if(QDMI_GENERATE_TEMPLATE)
  message(FATAL_ERROR
    "QDMI template generation is unavailable in QDMI-Perceval. "
    "Build templates/device directly, or use the upstream QDMI template generator.")
endif()

add_subdirectory(device)

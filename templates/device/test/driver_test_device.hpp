/*
 * Copyright (c) 2024 - 2026 QDMI Maintainers
 * All rights reserved.
 *
 * Licensed under the Apache License v2.0 with LLVM Exceptions (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 * https://llvm.org/LICENSE.txt
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS, WITHOUT
 * WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied. See the
 * License for the specific language governing permissions and limitations under
 * the License.
 *
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 */

#pragma once

#include "runtime.hpp"

#include <cstddef>

#if defined(_WIN32)
#define PCVL_DRIVER_TEST_EXPORT __declspec(dllexport)
#else
#define PCVL_DRIVER_TEST_EXPORT __attribute__((visibility("default")))
#endif

// Test-only DSO hooks. No helper is linked into or exported by the production
// DSO.
extern "C" {
PCVL_DRIVER_TEST_EXPORT void PCVL_QDMI_test_set_runtime(pcvl::Runtime *runtime);
PCVL_DRIVER_TEST_EXPORT std::size_t PCVL_QDMI_test_runtime_references();
}

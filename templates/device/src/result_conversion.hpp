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

#include "pcvl_qdmi/device.h"
#include "photonic_model.hpp"

#include <cstddef>
#include <nlohmann/json.hpp>
#include <vector>

namespace pcvl {

// Convert measured legacy Perceval results using an explicit dual-rail profile.
// Failure leaves output unchanged. Allocation failures may throw to the C ABI
// exception guard; no Python code or result_mapping callback is ever executed.
int convert_result(const nlohmann::json &outer_response,
                   const PhotonicProfile &profile, QDMI_Job_Result selector,
                   std::vector<std::byte> &output);

} // namespace pcvl

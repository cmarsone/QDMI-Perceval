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

#include <array>
#include <cstddef>
#include <cstdint>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <vector>

namespace pcvl {

struct LogicalQubit {
  size_t index = 0;
  std::array<size_t, 2> modes{};
};

struct LogicalOperation {
  std::string name;
  size_t qubits_num = 0;
  size_t parameters_num = 0;
  std::vector<std::vector<size_t>> sites;
  std::optional<double> fidelity;
  std::optional<std::uint64_t> duration;
};

struct PhotonicProfile {
  size_t mode_count = 0;
  // Sorted by logical site index. Bitstrings use this order, most significant
  // first.
  std::vector<LogicalQubit> qubits;
  std::vector<LogicalOperation> operations;
  // Unmapped modes must match these occupations (zero unless declared
  // ancillas).
  std::vector<size_t> fixed_occupations;
  std::optional<std::string> duration_unit;
  double duration_scale_factor = 1.;
};

// Adapter-specific schema v1, not a native Perceval PlatformSpecs schema.
// The output remains unchanged on invalid input. Allocation failures may throw.
bool parse_photonic_profile(const nlohmann::json &value,
                            PhotonicProfile &output);

} // namespace pcvl

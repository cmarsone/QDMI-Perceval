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

#include "photonic_model.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include <string_view>
#include <utility>

namespace pcvl {
namespace {
using Json = nlohmann::json;

std::optional<size_t> size_number(const Json &value) {
  if (value.is_number_unsigned()) {
    const auto number = value.get<std::uint64_t>();
    if (number <= std::numeric_limits<size_t>::max()) {
      return static_cast<size_t>(number);
    }
  } else if (value.is_number_integer()) {
    const auto number = value.get<std::int64_t>();
    if (number >= 0 && static_cast<std::uint64_t>(number) <=
                           std::numeric_limits<size_t>::max()) {
      return static_cast<size_t>(number);
    }
  }
  return std::nullopt;
}

std::optional<size_t> size_field(const Json &object, const char *key) {
  const auto it = object.find(key);
  return it == object.end() ? std::nullopt : size_number(*it);
}

bool name_string(const Json &value) {
  if (!value.is_string()) {
    return false;
  }
  const auto &text = value.get_ref<const std::string &>();
  return !text.empty() &&
         std::none_of(text.begin(), text.end(),
                      [](unsigned char c) { return c < 0x20 || c == 0x7f; });
}

bool known_unit(std::string_view value) {
  return value == "s" || value == "ms" || value == "us" || value == "ns" ||
         value == "ps";
}
} // namespace

bool parse_photonic_profile(const Json &value, PhotonicProfile &output) {
  if (!value.is_object() || !value.contains("version") ||
      size_field(value, "version") != 1 || !value.contains("encoding") ||
      value["encoding"] != "dual_rail") {
    return false;
  }
  const auto mode_count = size_field(value, "mode_count");
  if (!mode_count || *mode_count == 0 || *mode_count > 4096 ||
      !value.contains("qubits") || !value["qubits"].is_array() ||
      value["qubits"].empty() || value["qubits"].size() > 1024 ||
      value["qubits"].size() > *mode_count / 2 ||
      !value.contains("operations") || !value["operations"].is_array() ||
      value["operations"].size() > 4096) {
    return false;
  }
  PhotonicProfile candidate;
  candidate.mode_count = *mode_count;
  candidate.fixed_occupations.resize(*mode_count, 0);
  std::set<size_t> indices;
  std::set<size_t> occupied_modes;
  for (const auto &qubit : value["qubits"]) {
    if (!qubit.is_object()) {
      return false;
    }
    const auto index = size_field(qubit, "index");
    if (!index || !indices.insert(*index).second || !qubit.contains("modes") ||
        !qubit["modes"].is_array() || qubit["modes"].size() != 2) {
      return false;
    }
    const auto zero = size_number(qubit["modes"][0]);
    const auto one = size_number(qubit["modes"][1]);
    if (!zero || !one || *zero >= *mode_count || *one >= *mode_count ||
        !occupied_modes.insert(*zero).second ||
        !occupied_modes.insert(*one).second) {
      return false;
    }
    candidate.qubits.push_back({*index, {*zero, *one}});
  }
  std::sort(candidate.qubits.begin(), candidate.qubits.end(),
            [](const auto &left, const auto &right) {
              return left.index < right.index;
            });
  if (value.contains("ancillas")) {
    if (!value["ancillas"].is_array() ||
        value["ancillas"].size() > *mode_count) {
      return false;
    }
    for (const auto &ancilla : value["ancillas"]) {
      if (!ancilla.is_object()) {
        return false;
      }
      const auto mode = size_field(ancilla, "mode");
      const auto photons = size_field(ancilla, "photons");
      if (!mode || !photons || *mode >= *mode_count ||
          !occupied_modes.insert(*mode).second) {
        return false;
      }
      candidate.fixed_occupations[*mode] = *photons;
    }
  }
  if (value.contains("duration_unit")) {
    if (!value["duration_unit"].is_string() ||
        !known_unit(value["duration_unit"].get_ref<const std::string &>())) {
      return false;
    }
    candidate.duration_unit = value["duration_unit"].get<std::string>();
  }
  if (value.contains("duration_scale_factor")) {
    if (!candidate.duration_unit ||
        !value["duration_scale_factor"].is_number()) {
      return false;
    }
    const auto factor = value["duration_scale_factor"].get<double>();
    if (!std::isfinite(factor) || factor <= 0.) {
      return false;
    }
    candidate.duration_scale_factor = factor;
  }
  std::set<std::string> names;
  for (const auto &operation : value["operations"]) {
    if (!operation.is_object() || !operation.contains("name") ||
        !name_string(operation["name"])) {
      return false;
    }
    LogicalOperation op;
    op.name = operation["name"].get<std::string>();
    const auto arity = size_field(operation, "qubits_num");
    const auto parameters = size_field(operation, "parameters_num");
    if (!names.insert(op.name).second || !arity || *arity == 0 ||
        *arity > candidate.qubits.size() || !parameters || *parameters > 1024 ||
        !operation.contains("sites") || !operation["sites"].is_array() ||
        operation["sites"].empty() || operation["sites"].size() > 65536) {
      return false;
    }
    op.qubits_num = *arity;
    op.parameters_num = *parameters;
    std::set<std::vector<size_t>> tuples;
    for (const auto &sites : operation["sites"]) {
      if (!sites.is_array() || sites.size() != *arity) {
        return false;
      }
      std::vector<size_t> tuple;
      std::set<size_t> unique;
      for (const auto &site : sites) {
        const auto index = size_number(site);
        if (!index || !indices.contains(*index) ||
            !unique.insert(*index).second) {
          return false;
        }
        tuple.push_back(*index);
      }
      if (!tuples.insert(tuple).second) {
        return false;
      }
      op.sites.push_back(std::move(tuple));
    }
    if (operation.contains("fidelity")) {
      if (!operation["fidelity"].is_number()) {
        return false;
      }
      const auto fidelity = operation["fidelity"].get<double>();
      if (!std::isfinite(fidelity) || fidelity < 0. || fidelity > 1.) {
        return false;
      }
      op.fidelity = fidelity;
    }
    if (operation.contains("duration")) {
      const auto &duration = operation["duration"];
      if (!candidate.duration_unit || !duration.is_number_integer() ||
          (!duration.is_number_unsigned() &&
           duration.get<std::int64_t>() < 0)) {
        return false;
      }
      op.duration = duration.get<std::uint64_t>();
    }
    candidate.operations.push_back(std::move(op));
  }
  output = std::move(candidate);
  return true;
}
} // namespace pcvl

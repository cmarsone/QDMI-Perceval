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

#include "result_conversion.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <zlib.h>

namespace pcvl {
namespace {

constexpr size_t MAX_INPUT_BYTES = 16 * 1024 * 1024;
constexpr size_t MAX_OUTPUT_BYTES = 64 * 1024 * 1024;
constexpr size_t MAX_DENSE_QUBITS = 20;
constexpr size_t MAX_UNWRAPS = 4;
constexpr std::string_view PREFIX = ":PCVL:";
constexpr std::string_view ZIP_PREFIX = ":PCVL:zip:";

enum class MeasurementKind { Counts, Samples, Probabilities };

struct Measurement {
  MeasurementKind kind = MeasurementKind::Counts;
  std::map<std::string, size_t> counts;
  std::map<std::string, double> probabilities;
  std::vector<std::string> samples;
  size_t total = 0;
};

struct Encoding {
  size_t mode_count = 0;
  std::vector<LogicalQubit> qubits;
  std::vector<bool> mapped;
  std::vector<size_t> fixed;
};

bool supported_selector(QDMI_Job_Result selector) {
  return selector == QDMI_JOB_RESULT_SHOTS ||
         selector == QDMI_JOB_RESULT_HIST_KEYS ||
         selector == QDMI_JOB_RESULT_HIST_VALUES ||
         selector == QDMI_JOB_RESULT_PROBABILITIES_DENSE ||
         selector == QDMI_JOB_RESULT_PROBABILITIES_SPARSE_KEYS ||
         selector == QDMI_JOB_RESULT_PROBABILITIES_SPARSE_VALUES;
}

int prepare_encoding(const PhotonicProfile &profile, Encoding &encoding) {
  if (profile.mode_count == 0 || profile.qubits.empty() ||
      profile.mode_count > MAX_OUTPUT_BYTES / sizeof(size_t) ||
      (!profile.fixed_occupations.empty() &&
       profile.fixed_occupations.size() != profile.mode_count)) {
    return QDMI_ERROR_NOTSUPPORTED;
  }
  encoding.mode_count = profile.mode_count;
  encoding.qubits = profile.qubits;
  std::ranges::sort(encoding.qubits, {}, &LogicalQubit::index);
  encoding.mapped.resize(profile.mode_count, false);
  encoding.fixed = profile.fixed_occupations.empty()
                       ? std::vector<size_t>(profile.mode_count, 0)
                       : profile.fixed_occupations;
  std::optional<size_t> previous;
  for (const auto &qubit : encoding.qubits) {
    if (previous == qubit.index || qubit.modes[0] == qubit.modes[1]) {
      return QDMI_ERROR_NOTSUPPORTED;
    }
    previous = qubit.index;
    for (const auto mode : qubit.modes) {
      if (mode >= profile.mode_count || encoding.mapped[mode]) {
        return QDMI_ERROR_NOTSUPPORTED;
      }
      encoding.mapped[mode] = true;
    }
  }
  return QDMI_SUCCESS;
}

bool unsigned_number(std::string_view text, size_t &number) {
  if (text.empty() || !std::ranges::all_of(text, [](unsigned char c) {
        return c >= '0' && c <= '9';
      })) {
    return false;
  }
  const auto result =
      std::from_chars(text.data(), text.data() + text.size(), number);
  return result.ec == std::errc{} && result.ptr == text.data() + text.size();
}

bool probability_number(std::string_view text, double &number) {
  if (text.empty()) {
    return false;
  }
  // Floating-point from_chars requires macOS 26 in Apple's libc++; the JSON
  // parser provides a portable, locale-independent strict decimal grammar.
  const auto parsed =
      nlohmann::json::parse(text.begin(), text.end(), nullptr, false);
  if (!parsed.is_number()) {
    return false;
  }
  number = parsed.get<double>();
  return std::isfinite(number) && number >= 0 && number <= 1;
}

long double legacy_rounding_bound(double probability) {
  if (probability == 0) {
    return 0;
  }
  // v1.1 simple_float(..., precision=1e-6, nsimplify=False) rounds absolute
  // values for exponents <= 3, otherwise rounds the scaled mantissa.
  // https://github.com/Quandela/Perceval/blob/v1.1.0/perceval/utils/format.py#L34
  auto scaled = probability;
  long double scale = 1;
  size_t exponent = 0;
  while (scaled < 1) {
    scaled *= 10;
    scale *= 0.1L;
    ++exponent;
  }
  return 5.e-7L * (exponent <= 3 ? 1.L : scale);
}

// State syntax and rail convention are documented in Perceval v1.1.0:
// https://github.com/Quandela/Perceval/blob/v1.1.0/perceval/components/port.py#L136
int logical_state(std::string_view text, const Encoding &encoding,
                  std::string &bits) {
  if (text.size() < 2 || text.front() != '|' || text.back() != '>') {
    return QDMI_ERROR_FATAL;
  }
  text.remove_prefix(1);
  text.remove_suffix(1);
  if (text.find_first_of("{}") != std::string_view::npos) {
    int depth = 0;
    for (const auto c : text) {
      if (c == '{') {
        ++depth;
      } else if (c == '}' && --depth < 0) {
        return QDMI_ERROR_FATAL;
      }
    }
    return depth == 0 ? QDMI_ERROR_NOTSUPPORTED : QDMI_ERROR_FATAL;
  }
  std::vector<size_t> occupations;
  if (!text.empty()) {
    while (true) {
      const auto comma = text.find(',');
      const auto token = text.substr(0, comma);
      size_t value = 0;
      if (!unsigned_number(token, value)) {
        return QDMI_ERROR_FATAL;
      }
      occupations.push_back(value);
      if (comma == std::string_view::npos) {
        break;
      }
      text.remove_prefix(comma + 1);
    }
  }
  if (occupations.size() != encoding.mode_count) {
    return QDMI_ERROR_NOTSUPPORTED;
  }
  for (size_t mode = 0; mode < encoding.mode_count; ++mode) {
    if (!encoding.mapped[mode] && occupations[mode] != encoding.fixed[mode]) {
      return QDMI_ERROR_NOTSUPPORTED;
    }
  }
  bits.reserve(encoding.qubits.size());
  for (const auto &qubit : encoding.qubits) {
    const auto first = occupations[qubit.modes[0]];
    const auto second = occupations[qubit.modes[1]];
    if (first == 1 && second == 0) {
      bits.push_back('0');
    } else if (first == 0 && second == 1) {
      bits.push_back('1');
    } else {
      return QDMI_ERROR_NOTSUPPORTED;
    }
  }
  return QDMI_SUCCESS;
}

int base64_digit(unsigned char c) {
  if (c >= 'A' && c <= 'Z') {
    return c - 'A';
  }
  if (c >= 'a' && c <= 'z') {
    return c - 'a' + 26;
  }
  if (c >= '0' && c <= '9') {
    return c - '0' + 52;
  }
  if (c == '+') {
    return 62;
  }
  return c == '/' ? 63 : -1;
}

int decode_base64(std::string_view text, std::vector<unsigned char> &decoded) {
  if (text.empty() || text.size() % 4 != 0) {
    return QDMI_ERROR_FATAL;
  }
  decoded.reserve(text.size() / 4 * 3);
  for (size_t index = 0; index < text.size(); index += 4) {
    const auto a = base64_digit(static_cast<unsigned char>(text[index]));
    const auto b = base64_digit(static_cast<unsigned char>(text[index + 1]));
    const auto c =
        text[index + 2] == '='
            ? -2
            : base64_digit(static_cast<unsigned char>(text[index + 2]));
    const auto d =
        text[index + 3] == '='
            ? -2
            : base64_digit(static_cast<unsigned char>(text[index + 3]));
    const bool final = index + 4 == text.size();
    if (a < 0 || b < 0 || c == -1 || d == -1 ||
        (c == -2 && (d != -2 || !final || (b & 15) != 0)) ||
        (d == -2 && (!final || (c >= 0 && (c & 3) != 0)))) {
      return QDMI_ERROR_FATAL;
    }
    decoded.push_back(static_cast<unsigned char>((a << 2) | (b >> 4)));
    if (c >= 0) {
      decoded.push_back(static_cast<unsigned char>((b << 4) | (c >> 2)));
      if (d >= 0) {
        decoded.push_back(static_cast<unsigned char>((c << 6) | d));
      }
    }
  }
  return QDMI_SUCCESS;
}

int inflate_text(std::string_view encoded, std::string &text) {
  std::vector<unsigned char> compressed;
  const auto rc = decode_base64(encoded, compressed);
  if (rc != QDMI_SUCCESS) {
    return rc;
  }
  z_stream stream{};
  if (inflateInit(&stream) != Z_OK) {
    return QDMI_ERROR_FATAL;
  }
  struct EndInflate {
    z_stream *stream;
    ~EndInflate() { inflateEnd(stream); }
  } guard{&stream};
  stream.next_in = compressed.data();
  stream.avail_in = static_cast<uInt>(compressed.size());
  std::array<char, 16384> buffer{};
  while (true) {
    stream.next_out = reinterpret_cast<Bytef *>(buffer.data());
    stream.avail_out = static_cast<uInt>(buffer.size());
    const auto status = inflate(&stream, Z_NO_FLUSH);
    const auto produced = buffer.size() - stream.avail_out;
    if (produced > MAX_INPUT_BYTES - text.size()) {
      return QDMI_ERROR_NOTSUPPORTED;
    }
    text.append(buffer.data(), produced);
    if (status == Z_STREAM_END) {
      return stream.avail_in == 0 ? QDMI_SUCCESS : QDMI_ERROR_FATAL;
    }
    if (status != Z_OK || (produced == 0 && stream.avail_in == 0)) {
      return QDMI_ERROR_FATAL;
    }
  }
}

// The cloud envelope contains JSON text; legacy values inside that JSON use
// :PCVL: tags. Compression wraps the entire tagged UTF-8 text (not protobuf).
// https://github.com/Quandela/Perceval/blob/v1.1.0/perceval/runtime/remote_job.py#L325
// https://github.com/Quandela/Perceval/blob/v1.1.0/perceval/serialization/serialize.py#L61
int extract_measurement_text(const nlohmann::json &outer, std::string &text) {
  if (!outer.is_object()) {
    return QDMI_ERROR_FATAL;
  }
  if (outer.contains("results_list") ||
      (outer.contains("job_context") && outer["job_context"].is_object() &&
       outer["job_context"].contains("result_mapping")) ||
      outer.value("header", nlohmann::json{}) == "pcvlar") {
    return QDMI_ERROR_NOTSUPPORTED;
  }
  if (!outer.contains("results") || !outer["results"].is_string()) {
    return QDMI_ERROR_FATAL;
  }
  const auto &outer_text = outer["results"].get_ref<const std::string &>();
  if (outer_text.size() > MAX_INPUT_BYTES) {
    return QDMI_ERROR_NOTSUPPORTED;
  }
  text = outer_text;
  size_t unwraps = 0;
  while (true) {
    if (text.size() > MAX_INPUT_BYTES) {
      return QDMI_ERROR_NOTSUPPORTED;
    }
    if (text.empty() || text.find('\0') != std::string::npos) {
      return QDMI_ERROR_FATAL;
    }
    if (text.starts_with("pcvlar")) {
      return QDMI_ERROR_NOTSUPPORTED;
    }
    if (text.starts_with(PREFIX) && !text.starts_with(ZIP_PREFIX)) {
      return QDMI_SUCCESS;
    }
    if (unwraps++ == MAX_UNWRAPS) {
      return QDMI_ERROR_NOTSUPPORTED;
    }
    if (text.starts_with(ZIP_PREFIX)) {
      std::string inflated;
      const auto rc = inflate_text(
          std::string_view(text).substr(ZIP_PREFIX.size()), inflated);
      if (rc != QDMI_SUCCESS) {
        return rc;
      }
      text = std::move(inflated);
      continue;
    }
    auto inner = nlohmann::json::parse(text, nullptr, false);
    if (inner.is_discarded() || !inner.is_object()) {
      return QDMI_ERROR_FATAL;
    }
    if (inner.contains("results_list") ||
        (inner.contains("job_context") && inner["job_context"].is_object() &&
         inner["job_context"].contains("result_mapping")) ||
        inner.value("header", nlohmann::json{}) == "pcvlar") {
      return QDMI_ERROR_NOTSUPPORTED;
    }
    if (!inner.contains("results") || !inner["results"].is_string()) {
      return QDMI_ERROR_FATAL;
    }
    text = inner["results"].get<std::string>();
  }
}

int add_count(Measurement &measurement, const std::string &bits, size_t count) {
  if (count > std::numeric_limits<size_t>::max() - measurement.total) {
    return QDMI_ERROR_FATAL;
  }
  measurement.total += count;
  if (count != 0) {
    measurement.counts[bits] += count;
  }
  return QDMI_SUCCESS;
}

int parse_dictionary(std::string_view text, const Encoding &encoding,
                     Measurement &measurement) {
  if (text.size() < 2 || text.front() != '{' || text.back() != '}') {
    return QDMI_ERROR_FATAL;
  }
  text.remove_prefix(1);
  text.remove_suffix(1);
  if (text.empty()) {
    return QDMI_SUCCESS;
  }
  std::set<std::string> seen;
  long double mass = 0;
  long double rounding_uncertainty = 0;
  while (true) {
    const auto separator = text.find(';');
    const auto entry = text.substr(0, separator);
    const auto equals = entry.rfind('=');
    if (equals == std::string_view::npos) {
      return QDMI_ERROR_FATAL;
    }
    std::string bits;
    const auto rc = logical_state(entry.substr(0, equals), encoding, bits);
    if (rc != QDMI_SUCCESS) {
      return rc;
    }
    if (!seen.insert(bits).second) {
      return QDMI_ERROR_FATAL;
    }
    const auto value = entry.substr(equals + 1);
    if (measurement.kind == MeasurementKind::Counts) {
      size_t count = 0;
      if (!unsigned_number(value, count)) {
        return QDMI_ERROR_FATAL;
      }
      const auto count_rc = add_count(measurement, bits, count);
      if (count_rc != QDMI_SUCCESS) {
        return count_rc;
      }
    } else {
      double probability = 0;
      if (!probability_number(value, probability)) {
        return QDMI_ERROR_FATAL;
      }
      mass += static_cast<long double>(probability);
      rounding_uncertainty += legacy_rounding_bound(probability);
      if (probability != 0) {
        measurement.probabilities.emplace(std::move(bits), probability);
      }
    }
    if (separator == std::string_view::npos) {
      break;
    }
    text.remove_prefix(separator + 1);
  }
  if (measurement.kind == MeasurementKind::Probabilities &&
      std::abs(mass - 1.L) > std::min(rounding_uncertainty + 1.e-9L, 1.e-4L)) {
    return QDMI_ERROR_FATAL;
  }
  return QDMI_SUCCESS;
}

// BSSamples stores a unique state table followed by '/' and ordered indices.
// https://github.com/Quandela/Perceval/blob/v1.1.0/perceval/serialization/_state_serialization.py#L68
int parse_samples(std::string_view text, const Encoding &encoding,
                  bool capture_order, Measurement &measurement) {
  const auto slash = text.find('/');
  if (slash == std::string_view::npos ||
      text.find('/', slash + 1) != std::string_view::npos) {
    return QDMI_ERROR_FATAL;
  }
  auto states = text.substr(0, slash);
  auto indices = text.substr(slash + 1);
  if (states.empty() || indices.empty()) {
    return states.empty() && indices.empty() ? QDMI_SUCCESS : QDMI_ERROR_FATAL;
  }
  std::vector<std::string> table;
  std::set<std::string> seen;
  while (true) {
    const auto separator = states.find(';');
    std::string bits;
    const auto rc = logical_state(states.substr(0, separator), encoding, bits);
    if (rc != QDMI_SUCCESS) {
      return rc;
    }
    if (!seen.insert(bits).second) {
      return QDMI_ERROR_FATAL;
    }
    table.push_back(std::move(bits));
    if (separator == std::string_view::npos) {
      break;
    }
    states.remove_prefix(separator + 1);
  }
  size_t sample_bytes = 1;
  while (true) {
    const auto separator = indices.find(';');
    size_t index = 0;
    if (!unsigned_number(indices.substr(0, separator), index) ||
        index >= table.size()) {
      return QDMI_ERROR_FATAL;
    }
    const auto &bits = table[index];
    if (capture_order) {
      const auto extra = bits.size() + (measurement.samples.empty() ? 0 : 1);
      if (extra > MAX_OUTPUT_BYTES - sample_bytes) {
        return QDMI_ERROR_NOTSUPPORTED;
      }
      sample_bytes += extra;
      measurement.samples.push_back(bits);
    }
    const auto rc = add_count(measurement, bits, 1);
    if (rc != QDMI_SUCCESS) {
      return rc;
    }
    if (separator == std::string_view::npos) {
      break;
    }
    indices.remove_prefix(separator + 1);
  }
  return QDMI_SUCCESS;
}

int parse_measurement(std::string_view text, const Encoding &encoding,
                      bool capture_order, Measurement &measurement) {
  text.remove_prefix(PREFIX.size());
  const auto colon = text.find(':');
  if (colon == std::string_view::npos || colon == 0) {
    return QDMI_ERROR_FATAL;
  }
  const auto tag = text.substr(0, colon);
  const auto data = text.substr(colon + 1);
  if (tag == "BSCount") {
    measurement.kind = MeasurementKind::Counts;
  } else if (tag == "BSDistribution") {
    measurement.kind = MeasurementKind::Probabilities;
  } else if (tag == "BSSamples") {
    measurement.kind = MeasurementKind::Samples;
    return parse_samples(data, encoding, capture_order, measurement);
  } else {
    return QDMI_ERROR_NOTSUPPORTED;
  }
  return parse_dictionary(data, encoding, measurement);
}

template <class T>
int numeric_output(const std::vector<T> &values,
                   std::vector<std::byte> &output) {
  if (values.size() > MAX_OUTPUT_BYTES / sizeof(T)) {
    return QDMI_ERROR_NOTSUPPORTED;
  }
  output.resize(values.size() * sizeof(T));
  if (!output.empty()) {
    std::memcpy(output.data(), values.data(), output.size());
  }
  return QDMI_SUCCESS;
}

template <class Range, class Key>
int csv_output(const Range &values, Key key, std::vector<std::byte> &output) {
  std::string text;
  bool first = true;
  for (const auto &value : values) {
    const std::string_view bits = key(value);
    const auto extra = bits.size() + (first ? 0 : 1);
    if (extra > MAX_OUTPUT_BYTES - 1 - text.size()) {
      return QDMI_ERROR_NOTSUPPORTED;
    }
    if (!first) {
      text.push_back(',');
    }
    text.append(bits);
    first = false;
  }
  output.resize(text.size() + 1);
  std::memcpy(output.data(), text.c_str(), text.size() + 1);
  return QDMI_SUCCESS;
}

int build_output(Measurement &measurement, size_t qubits,
                 QDMI_Job_Result selector, std::vector<std::byte> &output) {
  if (selector == QDMI_JOB_RESULT_SHOTS) {
    if (measurement.kind != MeasurementKind::Samples) {
      return QDMI_ERROR_NOTSUPPORTED;
    }
    return csv_output(
        measurement.samples,
        [](const auto &bits) -> std::string_view { return bits; }, output);
  }
  if (selector == QDMI_JOB_RESULT_HIST_KEYS ||
      selector == QDMI_JOB_RESULT_HIST_VALUES) {
    if (measurement.kind == MeasurementKind::Probabilities) {
      return QDMI_ERROR_NOTSUPPORTED;
    }
    if (selector == QDMI_JOB_RESULT_HIST_KEYS) {
      return csv_output(
          measurement.counts,
          [](const auto &entry) -> std::string_view { return entry.first; },
          output);
    }
    std::vector<size_t> values;
    values.reserve(measurement.counts.size());
    for (const auto &[bits, count] : measurement.counts) {
      (void)bits;
      values.push_back(count);
    }
    return numeric_output(values, output);
  }
  if (measurement.kind != MeasurementKind::Probabilities) {
    if (measurement.total == 0) {
      return QDMI_ERROR_FATAL;
    }
    for (const auto &[bits, count] : measurement.counts) {
      measurement.probabilities.emplace(
          bits,
          static_cast<double>(count) / static_cast<double>(measurement.total));
    }
  } else if (measurement.probabilities.empty()) {
    return QDMI_ERROR_FATAL;
  }
  if (selector == QDMI_JOB_RESULT_PROBABILITIES_SPARSE_KEYS) {
    return csv_output(
        measurement.probabilities,
        [](const auto &entry) -> std::string_view { return entry.first; },
        output);
  }
  std::vector<double> values;
  if (selector == QDMI_JOB_RESULT_PROBABILITIES_DENSE) {
    if (qubits > MAX_DENSE_QUBITS) {
      return QDMI_ERROR_NOTSUPPORTED;
    }
    values.resize(size_t{1} << qubits, 0);
    for (const auto &[bits, probability] : measurement.probabilities) {
      size_t index = 0;
      for (const auto bit : bits) {
        index = (index << 1) | static_cast<size_t>(bit - '0');
      }
      values[index] = probability;
    }
  } else {
    values.reserve(measurement.probabilities.size());
    for (const auto &[bits, probability] : measurement.probabilities) {
      (void)bits;
      values.push_back(probability);
    }
  }
  return numeric_output(values, output);
}

} // namespace

int convert_result(const nlohmann::json &outer_response,
                   const PhotonicProfile &profile, QDMI_Job_Result selector,
                   std::vector<std::byte> &output) {
  if (!supported_selector(selector)) {
    return QDMI_ERROR_NOTSUPPORTED;
  }
  Encoding encoding;
  const auto encoding_rc = prepare_encoding(profile, encoding);
  if (encoding_rc != QDMI_SUCCESS) {
    return encoding_rc;
  }
  std::string text;
  const auto text_rc = extract_measurement_text(outer_response, text);
  if (text_rc != QDMI_SUCCESS) {
    return text_rc;
  }
  Measurement measurement;
  const auto parse_rc = parse_measurement(
      text, encoding, selector == QDMI_JOB_RESULT_SHOTS, measurement);
  if (parse_rc != QDMI_SUCCESS) {
    return parse_rc;
  }
  std::vector<std::byte> converted;
  const auto rc =
      build_output(measurement, encoding.qubits.size(), selector, converted);
  if (rc == QDMI_SUCCESS) {
    output.swap(converted);
  }
  return rc;
}

} // namespace pcvl

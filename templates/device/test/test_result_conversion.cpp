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

#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <gtest/gtest.h>
#include <limits>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <zlib.h>

namespace {

using Json = nlohmann::json;
using Bytes = std::vector<std::byte>;

pcvl::PhotonicProfile rails(size_t qubits = 2) {
  pcvl::PhotonicProfile profile;
  profile.mode_count = qubits * 2;
  profile.fixed_occupations.resize(profile.mode_count, 0);
  for (size_t index = 0; index < qubits; ++index) {
    profile.qubits.push_back({index, {index * 2, index * 2 + 1}});
  }
  return profile;
}

std::string text_result(const Bytes &bytes) {
  EXPECT_FALSE(bytes.empty());
  if (bytes.empty()) {
    return {};
  }
  EXPECT_EQ(bytes.back(), std::byte{0});
  return {reinterpret_cast<const char *>(bytes.data()), bytes.size() - 1};
}

template <class T> std::vector<T> values_result(const Bytes &bytes) {
  EXPECT_EQ(bytes.size() % sizeof(T), 0U);
  std::vector<T> values(bytes.size() / sizeof(T));
  if (!bytes.empty()) {
    std::memcpy(values.data(), bytes.data(), bytes.size());
  }
  return values;
}

int convert(std::string_view tagged, QDMI_Job_Result selector, Bytes &output,
            const pcvl::PhotonicProfile &profile = rails()) {
  return pcvl::convert_result(Json{{"results", tagged}}, profile, selector,
                              output);
}

void rejected(std::string_view tagged, QDMI_Job_Result selector, int expected,
              const pcvl::PhotonicProfile &profile = rails()) {
  Bytes output{std::byte{0x42}, std::byte{0x17}};
  const auto original = output;
  EXPECT_EQ(convert(tagged, selector, output, profile), expected)
      << tagged.substr(0, 120);
  EXPECT_EQ(output, original);
}

std::string base64(const std::vector<unsigned char> &bytes) {
  constexpr std::string_view alphabet =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string output;
  for (size_t index = 0; index < bytes.size(); index += 3) {
    const unsigned a = bytes[index];
    const unsigned b = index + 1 < bytes.size() ? bytes[index + 1] : 0;
    const unsigned c = index + 2 < bytes.size() ? bytes[index + 2] : 0;
    output.push_back(alphabet[a >> 2]);
    output.push_back(alphabet[((a & 3) << 4) | (b >> 4)]);
    output.push_back(
        index + 1 < bytes.size() ? alphabet[((b & 15) << 2) | (c >> 6)] : '=');
    output.push_back(index + 2 < bytes.size() ? alphabet[c & 63] : '=');
  }
  return output;
}

std::vector<unsigned char> compressed(std::string_view text) {
  uLongf size = compressBound(static_cast<uLong>(text.size()));
  std::vector<unsigned char> bytes(size);
  EXPECT_EQ(compress2(bytes.data(), &size,
                      reinterpret_cast<const Bytef *>(text.data()),
                      static_cast<uLong>(text.size()), Z_DEFAULT_COMPRESSION),
            Z_OK);
  bytes.resize(size);
  return bytes;
}

std::string zipped(std::string_view text) {
  return ":PCVL:zip:" + base64(compressed(text));
}

constexpr std::string_view COUNTS = ":PCVL:BSCount:{|0,1,1,0>=3;|1,0,0,1>=1}";
constexpr std::string_view SAMPLES =
    ":PCVL:BSSamples:|0,1,1,0>;|1,0,0,1>/0;1;0;0";
constexpr std::string_view PROBS =
    ":PCVL:BSDistribution:{|0,1,1,0>=0.75;|1,0,0,1>=0.25}";

TEST(ResultConversion, CountsHistogramSharesSortedKeysAndExactValues) {
  Bytes output;
  ASSERT_EQ(convert(COUNTS, QDMI_JOB_RESULT_HIST_KEYS, output), QDMI_SUCCESS);
  EXPECT_EQ(text_result(output), "01,10");
  ASSERT_EQ(convert(COUNTS, QDMI_JOB_RESULT_HIST_VALUES, output), QDMI_SUCCESS);
  EXPECT_EQ(values_result<size_t>(output), (std::vector<size_t>{1, 3}));
}

TEST(ResultConversion, CountsProduceEmpiricalSparseProbabilities) {
  Bytes output;
  ASSERT_EQ(convert(COUNTS, QDMI_JOB_RESULT_PROBABILITIES_SPARSE_KEYS, output),
            QDMI_SUCCESS);
  EXPECT_EQ(text_result(output), "01,10");
  ASSERT_EQ(
      convert(COUNTS, QDMI_JOB_RESULT_PROBABILITIES_SPARSE_VALUES, output),
      QDMI_SUCCESS);
  EXPECT_EQ(values_result<double>(output), (std::vector<double>{0.25, 0.75}));
}

TEST(ResultConversion, DenseProbabilitiesUseMsbFirstIndicesAndFillZeros) {
  Bytes output;
  ASSERT_EQ(convert(COUNTS, QDMI_JOB_RESULT_PROBABILITIES_DENSE, output),
            QDMI_SUCCESS);
  EXPECT_EQ(values_result<double>(output),
            (std::vector<double>{0, 0.25, 0.75, 0}));
}

TEST(ResultConversion, SamplesPreserveMeasuredOrder) {
  Bytes output;
  ASSERT_EQ(convert(SAMPLES, QDMI_JOB_RESULT_SHOTS, output), QDMI_SUCCESS);
  EXPECT_EQ(text_result(output), "10,01,10,10");
}

TEST(ResultConversion, SamplesAlsoProduceCountsAndProbabilities) {
  Bytes output;
  ASSERT_EQ(convert(SAMPLES, QDMI_JOB_RESULT_HIST_VALUES, output),
            QDMI_SUCCESS);
  EXPECT_EQ(values_result<size_t>(output), (std::vector<size_t>{1, 3}));
  ASSERT_EQ(convert(SAMPLES, QDMI_JOB_RESULT_PROBABILITIES_DENSE, output),
            QDMI_SUCCESS);
  EXPECT_EQ(values_result<double>(output),
            (std::vector<double>{0, 0.25, 0.75, 0}));
}

TEST(ResultConversion, ProbabilitiesRemainExactWithoutInventedCounts) {
  Bytes output;
  ASSERT_EQ(convert(PROBS, QDMI_JOB_RESULT_PROBABILITIES_SPARSE_VALUES, output),
            QDMI_SUCCESS);
  EXPECT_EQ(values_result<double>(output), (std::vector<double>{0.25, 0.75}));
  for (const auto selector :
       {QDMI_JOB_RESULT_HIST_KEYS, QDMI_JOB_RESULT_HIST_VALUES,
        QDMI_JOB_RESULT_SHOTS}) {
    rejected(PROBS, selector, QDMI_ERROR_NOTSUPPORTED);
  }
}

TEST(ResultConversion, CountOrderingIsNotInventedAsShots) {
  rejected(COUNTS, QDMI_JOB_RESULT_SHOTS, QDMI_ERROR_NOTSUPPORTED);
}

TEST(ResultConversion, CloudJsonEnvelopeIsDecoded) {
  const auto inner =
      Json{{"results", COUNTS}, {"physical_perf", 0.1}, {"logical_perf", 1.0}}
          .dump();
  Bytes output;
  ASSERT_EQ(convert(inner, QDMI_JOB_RESULT_HIST_KEYS, output), QDMI_SUCCESS);
  EXPECT_EQ(text_result(output), "01,10");
}

TEST(ResultConversion, CompressedLegacyTagsAreDecoded) {
  for (const auto tag : {COUNTS, SAMPLES, PROBS}) {
    Bytes plain;
    Bytes packed;
    ASSERT_EQ(convert(tag, QDMI_JOB_RESULT_PROBABILITIES_DENSE, plain),
              QDMI_SUCCESS);
    ASSERT_EQ(convert(zipped(tag), QDMI_JOB_RESULT_PROBABILITIES_DENSE, packed),
              QDMI_SUCCESS);
    EXPECT_EQ(plain, packed);
  }
}

TEST(ResultConversion, EnvelopeAndCompressionShareFourUnwrapBudget) {
  std::string text(COUNTS);
  for (size_t count = 0; count < 3; ++count) {
    text = zipped(text);
  }
  text = Json{{"results", text}}.dump();
  Bytes output;
  EXPECT_EQ(convert(text, QDMI_JOB_RESULT_HIST_KEYS, output), QDMI_SUCCESS);
  rejected(zipped(text), QDMI_JOB_RESULT_HIST_KEYS, QDMI_ERROR_NOTSUPPORTED);
}

TEST(ResultConversion, AnnotationsAreNotSilentlyDiscarded) {
  rejected(":PCVL:BSCount:{|{P:H},0,0,1>=2}", QDMI_JOB_RESULT_HIST_KEYS,
           QDMI_ERROR_NOTSUPPORTED);
  rejected(":PCVL:BSCount:{|{0},0,0,1>=2}", QDMI_JOB_RESULT_HIST_KEYS,
           QDMI_ERROR_NOTSUPPORTED);
}

TEST(ResultConversion, LostOrMultiplePhotonsAreNotPostselected) {
  for (const auto state : {"|0,0,1,0>", "|1,1,1,0>", "|2,0,1,0>"}) {
    rejected(std::string(":PCVL:BSCount:{") + state + "=2}",
             QDMI_JOB_RESULT_HIST_KEYS, QDMI_ERROR_NOTSUPPORTED);
  }
}

TEST(ResultConversion, FockModeCountMustMatchProfileExactly) {
  for (const auto state : {"|>", "|1,0>", "|1,0,1,0,0>"}) {
    rejected(std::string(":PCVL:BSCount:{") + state + "=2}",
             QDMI_JOB_RESULT_HIST_KEYS, QDMI_ERROR_NOTSUPPORTED);
  }
}

TEST(ResultConversion, UnmappedAncillasMustHaveDeclaredOccupations) {
  auto profile = rails();
  profile.mode_count = 6;
  profile.fixed_occupations = {0, 0, 0, 0, 2, 0};
  Bytes output;
  ASSERT_EQ(convert(":PCVL:BSCount:{|1,0,0,1,2,0>=2}",
                    QDMI_JOB_RESULT_HIST_KEYS, output, profile),
            QDMI_SUCCESS);
  EXPECT_EQ(text_result(output), "01");
  rejected(":PCVL:BSCount:{|1,0,0,1,1,0>=2}", QDMI_JOB_RESULT_HIST_KEYS,
           QDMI_ERROR_NOTSUPPORTED, profile);
}

TEST(ResultConversion, UndeclaredUnmappedModesDefaultToVacuum) {
  auto profile = rails();
  profile.mode_count = 5;
  profile.fixed_occupations.clear();
  Bytes output;
  EXPECT_EQ(convert(":PCVL:BSCount:{|1,0,0,1,0>=2}", QDMI_JOB_RESULT_HIST_KEYS,
                    output, profile),
            QDMI_SUCCESS);
  rejected(":PCVL:BSCount:{|1,0,0,1,1>=2}", QDMI_JOB_RESULT_HIST_KEYS,
           QDMI_ERROR_NOTSUPPORTED, profile);
}

TEST(ResultConversion, QubitIndicesAndRailOrientationDetermineBitOrder) {
  auto profile = rails();
  profile.qubits = {{9, {1, 0}}, {2, {2, 3}}};
  Bytes output;
  ASSERT_EQ(convert(":PCVL:BSCount:{|1,0,1,0>=1}", QDMI_JOB_RESULT_HIST_KEYS,
                    output, profile),
            QDMI_SUCCESS);
  EXPECT_EQ(text_result(output), "01");
}

TEST(ResultConversion, InvalidCountNumbersAreRejectedWithoutChangingOutput) {
  for (const auto value : {"-1", "1.5", "true", "NaN", "+2", "2junk", ""}) {
    rejected(std::string(":PCVL:BSCount:{|1,0,1,0>=") + value + "}",
             QDMI_JOB_RESULT_HIST_VALUES, QDMI_ERROR_FATAL);
  }
  rejected(":PCVL:BSCount:{|1,0,1,0>=" +
               std::to_string(std::numeric_limits<size_t>::max()) + "0}",
           QDMI_JOB_RESULT_HIST_VALUES, QDMI_ERROR_FATAL);
}

TEST(ResultConversion, TotalCountOverflowIsRejected) {
  rejected(":PCVL:BSCount:{|1,0,1,0>=" +
               std::to_string(std::numeric_limits<size_t>::max()) +
               ";|1,0,0,1>=1}",
           QDMI_JOB_RESULT_HIST_VALUES, QDMI_ERROR_FATAL);
}

TEST(ResultConversion, MaximumRepresentableSingleCountIsPreservedExactly) {
  Bytes output;
  ASSERT_EQ(convert(":PCVL:BSCount:{|1,0,1,0>=" +
                        std::to_string(std::numeric_limits<size_t>::max()) +
                        "}",
                    QDMI_JOB_RESULT_HIST_VALUES, output),
            QDMI_SUCCESS);
  EXPECT_EQ(values_result<size_t>(output),
            (std::vector<size_t>{std::numeric_limits<size_t>::max()}));
}

TEST(ResultConversion,
     DuplicateDictionaryStatesIncludingZeroCountsAreRejected) {
  for (const auto tag :
       {":PCVL:BSCount:{|1,0,1,0>=0;|1,0,1,0>=2}",
        ":PCVL:BSDistribution:{|1,0,1,0>=0.5;|1,0,1,0>=0.5}"}) {
    rejected(tag, QDMI_JOB_RESULT_PROBABILITIES_DENSE, QDMI_ERROR_FATAL);
  }
}

TEST(ResultConversion, MalformedOccupationsAreRemoteErrors) {
  for (const auto state : {"1,0,1,0", "|1,,1,0>", "|1,0,1,>", "|-1,0,1,0>",
                           "|1.0,0,1,0>", "|true,0,1,0>", "|{P:H,0,1,0>"}) {
    rejected(std::string(":PCVL:BSCount:{") + state + "=2}",
             QDMI_JOB_RESULT_HIST_KEYS, QDMI_ERROR_FATAL);
  }
}

TEST(ResultConversion, InvalidProbabilityNumbersAreRejected) {
  for (const auto value :
       {"NaN", "inf", "-0.1", "1.1", "true", "0.5junk", ""}) {
    rejected(std::string(":PCVL:BSDistribution:{|1,0,1,0>=") + value + "}",
             QDMI_JOB_RESULT_PROBABILITIES_DENSE, QDMI_ERROR_FATAL);
  }
}

TEST(ResultConversion, ProbabilityMassIsCheckedWithoutRenormalization) {
  rejected(":PCVL:BSDistribution:{|1,0,1,0>=0.3;|1,0,0,1>=0.3}",
           QDMI_JOB_RESULT_PROBABILITIES_DENSE, QDMI_ERROR_FATAL);
  Bytes output;
  ASSERT_EQ(
      convert(":PCVL:BSDistribution:{|1,0,1,0>=0.5;|1,0,0,1>=0.4999999995}",
              QDMI_JOB_RESULT_PROBABILITIES_SPARSE_VALUES, output),
      QDMI_SUCCESS);
  EXPECT_EQ(values_result<double>(output),
            (std::vector<double>{0.5, 0.4999999995}));
}

TEST(ResultConversion, ScientificProbabilityNotationIsAccepted) {
  Bytes output;
  ASSERT_EQ(convert(":PCVL:BSDistribution:{|1,0,1,0>=2.5e-1;|1,0,0,1>=7.5E-1}",
                    QDMI_JOB_RESULT_PROBABILITIES_DENSE, output),
            QDMI_SUCCESS);
  EXPECT_EQ(values_result<double>(output),
            (std::vector<double>{0.25, 0.75, 0, 0}));
}

TEST(ResultConversion, LegacyRoundedThirdsAreAcceptedWithoutRenormalization) {
  Bytes output;
  ASSERT_EQ(convert(":PCVL:BSDistribution:{|1,0,1,0>=0.333333;|1,0,0,1>=0."
                    "333333;|0,1,1,0>=0.333333}",
                    QDMI_JOB_RESULT_PROBABILITIES_SPARSE_VALUES, output),
            QDMI_SUCCESS);
  EXPECT_EQ(values_result<double>(output),
            (std::vector<double>{0.333333, 0.333333, 0.333333}));
  rejected(":PCVL:BSDistribution:{|1,0,1,0>=0.99}",
           QDMI_JOB_RESULT_PROBABILITIES_DENSE, QDMI_ERROR_FATAL);
}

TEST(ResultConversion, LegacySmallProbabilitiesUseScaledMantissaRoundingBound) {
  const auto profile = rails(11);
  std::string tag = ":PCVL:BSDistribution:{";
  // simple_float(1/2048, nsimplify=False) serializes 0.0004882812 in v1.1.
  // The accumulated 1.024e-7 mass error exceeds a generic 1e-9 tolerance.
  for (size_t state = 0; state < 2048; ++state) {
    tag += state == 0 ? "|" : ";|";
    for (size_t bit = 0; bit < 11; ++bit) {
      if (bit != 0) {
        tag += ',';
      }
      tag += ((state >> (10 - bit)) & 1U) == 0 ? "1,0" : "0,1";
    }
    tag += ">=0.0004882812";
  }
  tag += '}';
  Bytes output;
  ASSERT_EQ(convert(tag, QDMI_JOB_RESULT_PROBABILITIES_SPARSE_VALUES, output,
                    profile),
            QDMI_SUCCESS);
  const auto values = values_result<double>(output);
  ASSERT_EQ(values.size(), 2048U);
  EXPECT_EQ(values.front(), 0.0004882812);
  EXPECT_EQ(values.back(), 0.0004882812);
  // The uncertainty budget is not multiplied by an unscaled 5e-7 per state.
  const auto offset = tag.find("0.0004882812");
  tag.replace(offset, std::string_view("0.0004882812").size(), "0.0004");
  rejected(tag, QDMI_JOB_RESULT_PROBABILITIES_SPARSE_VALUES, QDMI_ERROR_FATAL,
           profile);
}

TEST(ResultConversion, SampleIndicesMustBeUnsignedAndInRange) {
  for (const auto index : {"1", "-1", "true", "0.0", "0;", "0junk"}) {
    rejected(std::string(":PCVL:BSSamples:|1,0,1,0>/") + index,
             QDMI_JOB_RESULT_SHOTS, QDMI_ERROR_FATAL);
  }
}

TEST(ResultConversion, DuplicateSampleTableStatesAreRejected) {
  rejected(":PCVL:BSSamples:|1,0,1,0>;|1,0,1,0>/0;1", QDMI_JOB_RESULT_SHOTS,
           QDMI_ERROR_FATAL);
}

TEST(ResultConversion, KnownFormatsRejectFramingAndTrailingGarbage) {
  for (const auto tag :
       {":PCVL:BSCount:[]", ":PCVL:BSCount:{|1,0,1,0>=1};junk",
        ":PCVL:BSCount:{|1,0,1,0>=1;}", ":PCVL:BSSamples:|1,0,1,0>",
        ":PCVL:BSSamples:|1,0,1,0>/0/0", ":PCVL:BSSamples:/0",
        ":PCVL:BSSamples:|1,0,1,0>/"}) {
    rejected(tag, QDMI_JOB_RESULT_PROBABILITIES_DENSE, QDMI_ERROR_FATAL);
  }
}

TEST(ResultConversion, RawNulBytesCannotHideTrailingData) {
  auto tag = std::string(COUNTS) + '\0' + "ignored";
  rejected(tag, QDMI_JOB_RESULT_HIST_KEYS, QDMI_ERROR_FATAL);
  tag = Json{{"results", COUNTS}}.dump() + '\0' + "ignored";
  rejected(tag, QDMI_JOB_RESULT_HIST_KEYS, QDMI_ERROR_FATAL);
}

TEST(ResultConversion, PythonResultMappingsAreNeverExecuted) {
  rejected(Json{{"results", COUNTS},
                {"job_context", {{"result_mapping", {"os", "system"}}}}}
               .dump(),
           QDMI_JOB_RESULT_HIST_KEYS, QDMI_ERROR_NOTSUPPORTED);
  Bytes output{std::byte{1}};
  EXPECT_EQ(pcvl::convert_result(
                Json{{"results", COUNTS},
                     {"job_context", {{"result_mapping", {"os", "system"}}}}},
                rails(), QDMI_JOB_RESULT_HIST_KEYS, output),
            QDMI_ERROR_NOTSUPPORTED);
  EXPECT_EQ(output, Bytes{std::byte{1}});
}

TEST(ResultConversion, IteratedResultsAreNotSilentlyAggregated) {
  rejected(
      Json{{"results_list", Json::array({Json{{"results", COUNTS}}})}}.dump(),
      QDMI_JOB_RESULT_HIST_KEYS, QDMI_ERROR_NOTSUPPORTED);
  Bytes output;
  EXPECT_EQ(pcvl::convert_result(Json{{"results_list", Json::array()}}, rails(),
                                 QDMI_JOB_RESULT_HIST_KEYS, output),
            QDMI_ERROR_NOTSUPPORTED);
}

TEST(ResultConversion, UnknownTagsAndModernArchivesRemainUnsupported) {
  for (const auto tag : {":PCVL:StateVector:(1,0)*|1,0,1,0>",
                         ":PCVL:Unknown:payload", "pcvlar:zip:abc"}) {
    rejected(tag, QDMI_JOB_RESULT_HIST_KEYS, QDMI_ERROR_NOTSUPPORTED);
  }
  rejected(Json{{"header", "pcvlar"}, {"data", Json::array()}}.dump(),
           QDMI_JOB_RESULT_HIST_KEYS, QDMI_ERROR_NOTSUPPORTED);
}

TEST(ResultConversion, EmptyCountsAndSamplesHaveEmptyHistograms) {
  for (const auto tag : {":PCVL:BSCount:{}", ":PCVL:BSSamples:/"}) {
    Bytes output{std::byte{1}};
    ASSERT_EQ(convert(tag, QDMI_JOB_RESULT_HIST_KEYS, output), QDMI_SUCCESS);
    EXPECT_EQ(output, Bytes{std::byte{0}});
    ASSERT_EQ(convert(tag, QDMI_JOB_RESULT_HIST_VALUES, output), QDMI_SUCCESS);
    EXPECT_TRUE(output.empty());
    rejected(tag, QDMI_JOB_RESULT_PROBABILITIES_DENSE, QDMI_ERROR_FATAL);
  }
  Bytes output;
  ASSERT_EQ(convert(":PCVL:BSSamples:/", QDMI_JOB_RESULT_SHOTS, output),
            QDMI_SUCCESS);
  EXPECT_EQ(text_result(output), "");
  rejected(":PCVL:BSDistribution:{}", QDMI_JOB_RESULT_PROBABILITIES_DENSE,
           QDMI_ERROR_FATAL);
}

TEST(ResultConversion, ZeroCountsAreIgnoredOnlyAfterStateValidation) {
  Bytes output;
  ASSERT_EQ(convert(":PCVL:BSCount:{|1,0,1,0>=0;|1,0,0,1>=2}",
                    QDMI_JOB_RESULT_HIST_KEYS, output),
            QDMI_SUCCESS);
  EXPECT_EQ(text_result(output), "01");
  rejected(":PCVL:BSCount:{|0,0,1,0>=0}", QDMI_JOB_RESULT_HIST_KEYS,
           QDMI_ERROR_NOTSUPPORTED);
}

TEST(ResultConversion, ZeroProbabilityKeysAreAbsentFromSparseOutputs) {
  Bytes output;
  ASSERT_EQ(convert(":PCVL:BSDistribution:{|1,0,1,0>=0;|1,0,0,1>=1}",
                    QDMI_JOB_RESULT_PROBABILITIES_SPARSE_KEYS, output),
            QDMI_SUCCESS);
  EXPECT_EQ(text_result(output), "01");
}

TEST(ResultConversion, InvalidProfilesCannotCauseOutOfBoundsReads) {
  std::vector<pcvl::PhotonicProfile> profiles(1);
  auto profile = rails();
  profile.qubits[1].modes = {1, 3};
  profiles.push_back(profile);
  profile = rails();
  profile.qubits[1].modes[1] = 99;
  profiles.push_back(profile);
  profile = rails();
  profile.qubits[1].index = 0;
  profiles.push_back(profile);
  profile = rails();
  profile.fixed_occupations.resize(1);
  profiles.push_back(profile);
  for (const auto &invalid : profiles) {
    rejected(COUNTS, QDMI_JOB_RESULT_HIST_KEYS, QDMI_ERROR_NOTSUPPORTED,
             invalid);
  }
}

TEST(ResultConversion, DenseConversionCapsQubitCountButSparseRemainsAvailable) {
  auto profile = rails(21);
  std::string state = "|";
  for (size_t index = 0; index < 21; ++index) {
    state += index == 0 ? "1,0" : ",1,0";
  }
  state += '>';
  const auto tag = ":PCVL:BSCount:{" + state + "=1}";
  rejected(tag, QDMI_JOB_RESULT_PROBABILITIES_DENSE, QDMI_ERROR_NOTSUPPORTED,
           profile);
  Bytes output;
  EXPECT_EQ(
      convert(tag, QDMI_JOB_RESULT_PROBABILITIES_SPARSE_KEYS, output, profile),
      QDMI_SUCCESS);
  EXPECT_EQ(text_result(output), std::string(21, '0'));
}

TEST(ResultConversion, InvalidCompressionIsRejectedStrictly) {
  for (const auto tag :
       {":PCVL:zip:", ":PCVL:zip:!!!!", ":PCVL:zip:AB==", ":PCVL:zip:AAA",
        ":PCVL:zip:AAAA====", ":PCVL:zip:AAAA\nAAA", ":PCVL:zip:AAAA"}) {
    rejected(tag, QDMI_JOB_RESULT_HIST_KEYS, QDMI_ERROR_FATAL);
  }
}

TEST(ResultConversion, CompressedTrailingBytesAndTruncatedStreamsAreRejected) {
  auto bytes = compressed(COUNTS);
  bytes.push_back(0);
  rejected(":PCVL:zip:" + base64(bytes), QDMI_JOB_RESULT_HIST_KEYS,
           QDMI_ERROR_FATAL);
  bytes = compressed(COUNTS);
  bytes.pop_back();
  rejected(":PCVL:zip:" + base64(bytes), QDMI_JOB_RESULT_HIST_KEYS,
           QDMI_ERROR_FATAL);
}

TEST(ResultConversion, InflationCannotExceedSixteenMiB) {
  const std::string bomb(16 * 1024 * 1024 + 1, 'x');
  rejected(zipped(bomb), QDMI_JOB_RESULT_HIST_KEYS, QDMI_ERROR_NOTSUPPORTED);
}

TEST(ResultConversion, DirectInputCannotExceedSixteenMiB) {
  rejected(std::string(16 * 1024 * 1024 + 1, 'x'), QDMI_JOB_RESULT_HIST_KEYS,
           QDMI_ERROR_NOTSUPPORTED);
}

TEST(ResultConversion, ExpandedShotsCannotExceedSixtyFourMiB) {
  const auto profile = rails(1000);
  std::string tag = ":PCVL:BSSamples:|1,0";
  for (size_t index = 1; index < 1000; ++index) {
    tag += ",1,0";
  }
  tag += ">/0";
  for (size_t index = 1; index < 70000; ++index) {
    tag += ";0";
  }
  rejected(tag, QDMI_JOB_RESULT_SHOTS, QDMI_ERROR_NOTSUPPORTED, profile);
  // A histogram needs no expansion of the chronological sample strings.
  Bytes output;
  ASSERT_EQ(convert(tag, QDMI_JOB_RESULT_HIST_VALUES, output, profile),
            QDMI_SUCCESS);
  EXPECT_EQ(values_result<size_t>(output), (std::vector<size_t>{70000}));
}

TEST(ResultConversion, MalformedEnvelopesAreRemoteErrors) {
  for (const auto &response :
       {Json::array(), Json::object(), Json{{"results", 1}},
        Json{{"results", false}}, Json{{"results", "{"}}}) {
    Bytes output{std::byte{3}};
    EXPECT_EQ(pcvl::convert_result(response, rails(), QDMI_JOB_RESULT_HIST_KEYS,
                                   output),
              QDMI_ERROR_FATAL);
    EXPECT_EQ(output, Bytes{std::byte{3}});
  }
}

TEST(ResultConversion, StateVectorsAndCustomSelectorsAreNotFabricated) {
  for (const auto selector :
       {QDMI_JOB_RESULT_STATEVECTOR_DENSE,
        QDMI_JOB_RESULT_STATEVECTOR_SPARSE_KEYS,
        QDMI_JOB_RESULT_STATEVECTOR_SPARSE_VALUES, QDMI_JOB_RESULT_CUSTOM1}) {
    rejected(COUNTS, selector, QDMI_ERROR_NOTSUPPORTED);
  }
}

} // namespace

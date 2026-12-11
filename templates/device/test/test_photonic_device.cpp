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

#include "pcvl_qdmi/device.h"
#include "runtime.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <gtest/gtest.h>
#include <limits>
#include <memory>
#include <nlohmann/json.hpp>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace {
using Json = nlohmann::json;

class PhotonicRuntime final : public pcvl::Runtime {
public:
  std::deque<pcvl::HttpResponse> replies;
  std::vector<pcvl::HttpRequest> requests;
  pcvl::Clock::time_point time{};
  void push(long code, const std::string &body) {
    replies.push_back({pcvl::TransportError::None, code, body});
  }
  pcvl::HttpResponse request(const pcvl::HttpRequest &req) override {
    requests.push_back(req);
    if (replies.empty()) {
      ADD_FAILURE() << "Unexpected network request: " << req.method << " "
                    << req.url;
      return {pcvl::TransportError::Failure, 0, {}};
    }
    auto response = std::move(replies.front());
    replies.pop_front();
    return response;
  }
  pcvl::Clock::time_point now() const override { return time; }
  void sleep_for(std::chrono::milliseconds delay) override { time += delay; }
};

Json profile() {
  return Json::parse(R"({
    "version":1,"encoding":"dual_rail","mode_count":6,
    "qubits":[{"index":12,"modes":[2,3]},{"index":7,"modes":[0,1]}],
    "ancillas":[{"mode":4,"photons":1}],
    "operations":[
      {"name":"rz","qubits_num":1,"parameters_num":1,"sites":[[7],[12]],"fidelity":0.99,"duration":10},
      {"name":"cx","qubits_num":2,"parameters_num":0,"sites":[[7,12]],"duration":20},
      {"name":"cz","qubits_num":2,"parameters_num":0,"sites":[[7,12],[12,7]]},
      {"name":"h","qubits_num":1,"parameters_num":0,"sites":[[7],[12]]}
    ],"duration_unit":"ns","duration_scale_factor":1.0
  })");
}
const std::string COUNT_RESULT =
    ":PCVL:BSCount:{|1,0,0,1,1,0>=2;|0,1,1,0,1,0>=3}";
const std::string PROB_RESULT =
    ":PCVL:BSDistribution:{|0,1,1,0,1,0>=0.6;|1,0,0,1,1,0>=0.4}";
const std::string SAMPLE_RESULT =
    ":PCVL:BSSamples:|1,0,0,1,1,0>;|0,1,1,0,1,0>/0;1;0";

class PhotonicDeviceTest : public ::testing::Test {
protected:
  std::shared_ptr<PhotonicRuntime> runtime =
      std::make_shared<PhotonicRuntime>();
  std::vector<PCVL_QDMI_Device_Session> sessions;
  std::vector<PCVL_QDMI_Device_Job> jobs;
  PCVL_QDMI_Device_Session session = nullptr;
  void SetUp() override {
    pcvl::set_runtime_for_testing(runtime);
    ASSERT_EQ(PCVL_QDMI_device_initialize(), QDMI_SUCCESS);
    session = configured_session(profile());
    ASSERT_NE(session, nullptr);
    EXPECT_TRUE(runtime->requests.empty());
  }
  void TearDown() override {
    for (auto *job : jobs) {
      PCVL_QDMI_device_job_free(job);
    }
    for (auto *s : sessions) {
      PCVL_QDMI_device_session_free(s);
    }
    EXPECT_EQ(PCVL_QDMI_device_finalize(), QDMI_SUCCESS);
    EXPECT_TRUE(runtime->replies.empty());
    pcvl::set_runtime_for_testing(nullptr);
  }
  static int set_text(PCVL_QDMI_Device_Session s,
                      QDMI_Device_Session_Parameter param,
                      const std::string &text) {
    return PCVL_QDMI_device_session_set_parameter(s, param, text.size(),
                                                  text.data());
  }
  PCVL_QDMI_Device_Session allocated_session() {
    PCVL_QDMI_Device_Session s = nullptr;
    EXPECT_EQ(PCVL_QDMI_device_session_alloc(&s), QDMI_SUCCESS);
    sessions.push_back(s);
    EXPECT_EQ(set_text(s, QDMI_DEVICE_SESSION_PARAMETER_BASEURL,
                       "https://photonic.invalid"),
              QDMI_SUCCESS);
    EXPECT_EQ(set_text(s, QDMI_DEVICE_SESSION_PARAMETER_TOKEN, "test-token"),
              QDMI_SUCCESS);
    EXPECT_EQ(set_text(s, QDMI_DEVICE_SESSION_PARAMETER_CUSTOM1, "sim:device"),
              QDMI_SUCCESS);
    return s;
  }
  PCVL_QDMI_Device_Session configured_session(const Json &mapping) {
    auto *s = allocated_session();
    EXPECT_EQ(
        set_text(s, QDMI_DEVICE_SESSION_PARAMETER_CUSTOM2, mapping.dump()),
        QDMI_SUCCESS);
    EXPECT_EQ(PCVL_QDMI_device_session_init(s), QDMI_SUCCESS);
    return s;
  }
  PCVL_QDMI_Device_Session unmapped_session() {
    auto *s = allocated_session();
    EXPECT_EQ(PCVL_QDMI_device_session_init(s), QDMI_SUCCESS);
    return s;
  }
  using Reader = std::function<int(size_t, void *, size_t *)>;
  static std::string text(const Reader &read) {
    size_t bytes = 0;
    const int rc = read(0, nullptr, &bytes);
    EXPECT_EQ(rc, QDMI_SUCCESS);
    if (rc != QDMI_SUCCESS || bytes == 0) {
      return {};
    }
    std::vector<char> out(bytes, '!');
    EXPECT_EQ(read(bytes, out.data(), nullptr), QDMI_SUCCESS);
    EXPECT_EQ(out.back(), '\0');
    return {out.data(), out.size() - 1};
  }
  template <class T> static std::vector<T> array(const Reader &read) {
    size_t bytes = 0;
    const int rc = read(0, nullptr, &bytes);
    EXPECT_EQ(rc, QDMI_SUCCESS);
    if (rc != QDMI_SUCCESS) {
      return {};
    }
    EXPECT_EQ(bytes % sizeof(T), 0U);
    std::vector<T> out(bytes / sizeof(T));
    if (!out.empty()) {
      EXPECT_EQ(read(bytes, out.data(), nullptr), QDMI_SUCCESS);
    }
    return out;
  }
  static Reader device_read(PCVL_QDMI_Device_Session s,
                            QDMI_Device_Property prop) {
    return [=](size_t bytes, void *out, size_t *required) {
      return PCVL_QDMI_device_session_query_device_property(s, prop, bytes, out,
                                                            required);
    };
  }
  Reader device_read(QDMI_Device_Property prop) const {
    return device_read(session, prop);
  }
  static Reader site_read(PCVL_QDMI_Device_Session s, PCVL_QDMI_Site site,
                          QDMI_Site_Property prop) {
    return [=](size_t bytes, void *out, size_t *required) {
      return PCVL_QDMI_device_session_query_site_property(s, site, prop, bytes,
                                                          out, required);
    };
  }
  Reader site_read(PCVL_QDMI_Site site, QDMI_Site_Property prop) const {
    return site_read(session, site, prop);
  }
  static Reader operation_read(PCVL_QDMI_Device_Session s,
                               PCVL_QDMI_Operation op,
                               QDMI_Operation_Property prop) {
    return [=](size_t bytes, void *out, size_t *required) {
      return PCVL_QDMI_device_session_query_operation_property(
          s, op, 0, nullptr, 0, nullptr, prop, bytes, out, required);
    };
  }
  Reader operation_read(PCVL_QDMI_Operation op,
                        QDMI_Operation_Property prop) const {
    return operation_read(session, op, prop);
  }
  static Reader result_read(PCVL_QDMI_Device_Job job, QDMI_Job_Result result) {
    return [=](size_t bytes, void *out, size_t *required) {
      return PCVL_QDMI_device_job_get_results(job, 0, result, bytes, out,
                                              required);
    };
  }
  std::vector<PCVL_QDMI_Site> sites() {
    return array<PCVL_QDMI_Site>(device_read(QDMI_DEVICE_PROPERTY_SITES));
  }
  PCVL_QDMI_Operation operation(const std::string &name) {
    const auto ops = array<PCVL_QDMI_Operation>(
        device_read(QDMI_DEVICE_PROPERTY_OPERATIONS));
    for (auto *op : ops) {
      if (text(operation_read(op, QDMI_OPERATION_PROPERTY_NAME)) == name) {
        return op;
      }
    }
    ADD_FAILURE() << "Missing operation " << name;
    return nullptr;
  }
  PCVL_QDMI_Device_Job submitted_job(PCVL_QDMI_Device_Session s = nullptr) {
    PCVL_QDMI_Device_Job job = nullptr;
    EXPECT_EQ(PCVL_QDMI_device_session_create_device_job(
                  s == nullptr ? session : s, &job),
              QDMI_SUCCESS);
    jobs.push_back(job);
    const std::string program =
        R"({"pcvl_version":"1.0.0","payload":{"command":"sample_count"}})";
    const size_t size = program.size() + 1;
    const void *input = program.c_str();
    EXPECT_EQ(PCVL_QDMI_device_job_set_programs(
                  job, QDMI_PROGRAM_FORMAT_CUSTOM1, 1, &size, &input),
              QDMI_SUCCESS);
    runtime->push(201, R"({"job_id":"photonic-job"})");
    EXPECT_EQ(PCVL_QDMI_device_job_submit(job), QDMI_SUCCESS);
    return job;
  }
  void finish_with(const std::string &serialized, bool wrapped = false) {
    runtime->push(200, R"({"status":"success"})");
    const auto inner = Json{{"results", serialized}, {"physical_perf", 0.7}};
    runtime->push(
        200, Json{{"results", wrapped ? inner.dump() : serialized}}.dump());
  }
};

TEST_F(PhotonicDeviceTest,
       LocalMappingDefinesLogicalQubitsRatherThanModeCount) {
  EXPECT_EQ(array<size_t>(device_read(QDMI_DEVICE_PROPERTY_QUBITSNUM)),
            (std::vector<size_t>{2}));
  const auto values = sites();
  ASSERT_EQ(values.size(), 2U);
  EXPECT_NE(values[0], values[1]);
  EXPECT_EQ(array<size_t>(site_read(values[0], QDMI_SITE_PROPERTY_INDEX)),
            (std::vector<size_t>{7}));
  EXPECT_EQ(array<size_t>(site_read(values[1], QDMI_SITE_PROPERTY_INDEX)),
            (std::vector<size_t>{12}));
  EXPECT_EQ(array<size_t>(site_read(values[0], QDMI_SITE_PROPERTY_CUSTOM1)),
            (std::vector<size_t>{0, 1}));
  EXPECT_EQ(array<size_t>(site_read(values[1], QDMI_SITE_PROPERTY_CUSTOM1)),
            (std::vector<size_t>{2, 3}));
  bool is_zone = true;
  EXPECT_EQ(site_read(values[0], QDMI_SITE_PROPERTY_ISZONE)(sizeof(is_zone),
                                                            &is_zone, nullptr),
            QDMI_SUCCESS);
  EXPECT_FALSE(is_zone);
  EXPECT_TRUE(runtime->requests.empty());
}

TEST_F(PhotonicDeviceTest, LocalMappingIsReadonlyAfterInitAndSupportsProbes) {
  EXPECT_EQ(PCVL_QDMI_device_session_set_parameter(
                session, QDMI_DEVICE_SESSION_PARAMETER_CUSTOM2, 0, nullptr),
            QDMI_SUCCESS);
  EXPECT_EQ(set_text(session, QDMI_DEVICE_SESSION_PARAMETER_CUSTOM2,
                     profile().dump()),
            QDMI_ERROR_BADSTATE);
  EXPECT_TRUE(runtime->requests.empty());
}

TEST_F(PhotonicDeviceTest, ProfileRequiresValidVersionEncodingAndModeBounds) {
  for (const auto &mutation : std::vector<std::function<void(Json &)>>{
           [](Json &p) { p["version"] = 2; },
           [](Json &p) { p["encoding"] = "single_rail"; },
           [](Json &p) { p["mode_count"] = 0; },
           [](Json &p) { p["mode_count"] = 4097; },
           [](Json &p) { p["mode_count"] = -1; },
           [](Json &p) { p.erase("mode_count"); },
           [](Json &p) { p.erase("operations"); },
           [](Json &p) { p["operations"] = {}; },
           [](Json &p) { p["qubits"] = Json::array(); }}) {
    auto value = profile();
    mutation(value);
    EXPECT_EQ(set_text(allocated_session(),
                       QDMI_DEVICE_SESSION_PARAMETER_CUSTOM2, value.dump()),
              QDMI_ERROR_INVALIDARGUMENT)
        << value;
  }
  EXPECT_TRUE(runtime->requests.empty());
}

TEST_F(PhotonicDeviceTest, ProfileRejectsDuplicateOrOverlappingQubitRails) {
  for (const auto &mutation : std::vector<std::function<void(Json &)>>{
           [](Json &p) { p["qubits"][1]["index"] = 12; },
           [](Json &p) { p["qubits"][1]["index"] = -1; },
           [](Json &p) { p["qubits"][1]["modes"] = {0, 0}; },
           [](Json &p) { p["qubits"][1]["modes"] = {2, 0}; },
           [](Json &p) { p["qubits"][1]["modes"] = {0, 6}; },
           [](Json &p) { p["qubits"][1]["modes"] = {0}; }}) {
    auto value = profile();
    mutation(value);
    EXPECT_EQ(set_text(allocated_session(),
                       QDMI_DEVICE_SESSION_PARAMETER_CUSTOM2, value.dump()),
              QDMI_ERROR_INVALIDARGUMENT)
        << value;
  }
}

TEST_F(PhotonicDeviceTest, ProfileRejectsAncillasOutsideDeclaredUnusedModes) {
  for (const auto &ancillas : std::vector<Json>{
           Json::parse(R"([{"mode":0,"photons":1}])"),
           Json::parse(R"([{"mode":6,"photons":1}])"),
           Json::parse(R"([{"mode":4,"photons":1},{"mode":4,"photons":0}])"),
           Json::parse(R"([{"mode":4,"photons":-1}])")}) {
    auto value = profile();
    value["ancillas"] = ancillas;
    EXPECT_EQ(set_text(allocated_session(),
                       QDMI_DEVICE_SESSION_PARAMETER_CUSTOM2, value.dump()),
              QDMI_ERROR_INVALIDARGUMENT)
        << value;
  }
}

TEST_F(PhotonicDeviceTest, ProfileRejectsInvalidOperationDeclarations) {
  for (const auto &mutation : std::vector<std::function<void(Json &)>>{
           [](Json &p) { p["operations"][0]["name"] = ""; },
           [](Json &p) { p["operations"][0]["name"] = "cx"; },
           [](Json &p) { p["operations"][0]["qubits_num"] = 0; },
           [](Json &p) { p["operations"][0]["qubits_num"] = 3; },
           [](Json &p) { p["operations"][0]["parameters_num"] = 1025; },
           [](Json &p) { p["operations"][0]["sites"] = {{7, 12}}; },
           [](Json &p) { p["operations"][0]["sites"] = {{7}, {7}}; },
           [](Json &p) { p["operations"][1]["sites"] = {{7, 7}}; },
           [](Json &p) { p["operations"][1]["sites"] = {{7, 99}}; },
           [](Json &p) { p["operations"][0]["fidelity"] = 1.1; },
           [](Json &p) { p["operations"][0]["duration"] = -1; },
           [](Json &p) { p["duration_unit"] = "minutes"; },
           [](Json &p) { p.erase("duration_unit"); },
           [](Json &p) { p["duration_scale_factor"] = 0; }}) {
    auto value = profile();
    mutation(value);
    EXPECT_EQ(set_text(allocated_session(),
                       QDMI_DEVICE_SESSION_PARAMETER_CUSTOM2, value.dump()),
              QDMI_ERROR_INVALIDARGUMENT)
        << value;
  }
}

TEST_F(PhotonicDeviceTest,
       InvalidProfileDoesNotDestroyPreviousValidConfiguration) {
  auto *s = allocated_session();
  ASSERT_EQ(
      set_text(s, QDMI_DEVICE_SESSION_PARAMETER_CUSTOM2, profile().dump()),
      QDMI_SUCCESS);
  EXPECT_EQ(set_text(s, QDMI_DEVICE_SESSION_PARAMETER_CUSTOM2, "{}"),
            QDMI_ERROR_INVALIDARGUMENT);
  ASSERT_EQ(PCVL_QDMI_device_session_init(s), QDMI_SUCCESS);
  EXPECT_EQ(array<size_t>(device_read(s, QDMI_DEVICE_PROPERTY_QUBITSNUM)),
            (std::vector<size_t>{2}));
}

TEST_F(PhotonicDeviceTest,
       EmptyOperationsListRemainsAValidExplicitCapabilityList) {
  auto value = profile();
  value["operations"] = Json::array();
  auto *s = configured_session(value);
  size_t bytes = 99;
  EXPECT_EQ(device_read(s, QDMI_DEVICE_PROPERTY_OPERATIONS)(0, nullptr, &bytes),
            QDMI_SUCCESS);
  EXPECT_EQ(bytes, 0U);
  EXPECT_EQ(array<size_t>(device_read(s, QDMI_DEVICE_PROPERTY_QUBITSNUM)),
            (std::vector<size_t>{2}));
}

TEST_F(PhotonicDeviceTest,
       MetadataWithoutMappingDoesNotTurnModesIntoQubitsOrInventGates) {
  auto *s = unmapped_session();
  runtime->push(
      200,
      R"({"specs":{"constraints":{"max_mode_count":20},"available_commands":["probs","sample_count"],"architecture":"universal"}})");
  for (const auto prop :
       {QDMI_DEVICE_PROPERTY_QUBITSNUM, QDMI_DEVICE_PROPERTY_SITES,
        QDMI_DEVICE_PROPERTY_OPERATIONS, QDMI_DEVICE_PROPERTY_COUPLINGMAP}) {
    size_t bytes = 0;
    EXPECT_EQ(device_read(s, prop)(0, nullptr, &bytes),
              QDMI_ERROR_NOTSUPPORTED);
  }
  EXPECT_EQ(runtime->requests.size(), 1U);
}

TEST_F(PhotonicDeviceTest, MetadataProfileBuildsTheSameLogicalCapabilities) {
  auto *s = unmapped_session();
  runtime->push(200, Json{{"specs", {{"qdmi", profile()}}}}.dump());
  EXPECT_EQ(array<size_t>(device_read(s, QDMI_DEVICE_PROPERTY_QUBITSNUM)),
            (std::vector<size_t>{2}));
  EXPECT_EQ(
      array<PCVL_QDMI_Site>(device_read(s, QDMI_DEVICE_PROPERTY_SITES)).size(),
      2U);
  EXPECT_EQ(array<PCVL_QDMI_Operation>(
                device_read(s, QDMI_DEVICE_PROPERTY_OPERATIONS))
                .size(),
            4U);
  EXPECT_EQ(runtime->requests.size(), 1U);
}

TEST_F(PhotonicDeviceTest, InvalidProviderProfileIsFatalAndCanBeRetried) {
  auto *s = unmapped_session();
  runtime->push(200, R"({"specs":{"qdmi":{"version":999}}})");
  size_t bytes = 0;
  EXPECT_EQ(device_read(s, QDMI_DEVICE_PROPERTY_SITES)(0, nullptr, &bytes),
            QDMI_ERROR_FATAL);
  runtime->push(200, Json{{"specs", {{"qdmi", profile()}}}}.dump());
  EXPECT_EQ(
      array<PCVL_QDMI_Site>(device_read(s, QDMI_DEVICE_PROPERTY_SITES)).size(),
      2U);
}

TEST_F(PhotonicDeviceTest, HandlesAndLocalMappingSurviveStatusRefresh) {
  const auto before = sites();
  auto changed = profile();
  changed["qubits"][0]["index"] = 99;
  runtime->push(
      200, Json{{"status", "busy"}, {"specs", {{"qdmi", changed}}}}.dump());
  QDMI_Device_Status status = QDMI_DEVICE_STATUS_OFFLINE;
  EXPECT_EQ(device_read(QDMI_DEVICE_PROPERTY_STATUS)(sizeof(status), &status,
                                                     nullptr),
            QDMI_SUCCESS);
  EXPECT_EQ(status, QDMI_DEVICE_STATUS_BUSY);
  EXPECT_EQ(sites(), before);
  EXPECT_EQ(array<size_t>(site_read(before[1], QDMI_SITE_PROPERTY_INDEX)),
            (std::vector<size_t>{12}));
}

TEST_F(PhotonicDeviceTest, ProviderHandlesRemainStableAcrossMetadataRefresh) {
  auto *s = unmapped_session();
  runtime->push(200, Json{{"specs", {{"qdmi", profile()}}}}.dump());
  const auto before =
      array<PCVL_QDMI_Site>(device_read(s, QDMI_DEVICE_PROPERTY_SITES));
  runtime->push(200, R"({"status":"available","specs":{}})");
  QDMI_Device_Status status = QDMI_DEVICE_STATUS_OFFLINE;
  EXPECT_EQ(device_read(s, QDMI_DEVICE_PROPERTY_STATUS)(sizeof(status), &status,
                                                        nullptr),
            QDMI_SUCCESS);
  EXPECT_EQ(array<PCVL_QDMI_Site>(device_read(s, QDMI_DEVICE_PROPERTY_SITES)),
            before);
  ASSERT_EQ(before.size(), 2U);
  EXPECT_EQ(array<size_t>(site_read(s, before[0], QDMI_SITE_PROPERTY_INDEX)),
            (std::vector<size_t>{7}));
}

TEST_F(PhotonicDeviceTest,
       ForeignAndFabricatedHandlesAreRejectedWithoutDereference) {
  auto *other = configured_session(profile());
  const auto foreign =
      array<PCVL_QDMI_Site>(device_read(other, QDMI_DEVICE_PROPERTY_SITES));
  ASSERT_EQ(foreign.size(), 2U);
  EXPECT_EQ(
      site_read(foreign[0], QDMI_SITE_PROPERTY_INDEX)(0, nullptr, nullptr),
      QDMI_ERROR_INVALIDARGUMENT);
  const auto foreign_ops = array<PCVL_QDMI_Operation>(
      device_read(other, QDMI_DEVICE_PROPERTY_OPERATIONS));
  ASSERT_FALSE(foreign_ops.empty());
  EXPECT_EQ(operation_read(foreign_ops[0],
                           QDMI_OPERATION_PROPERTY_NAME)(0, nullptr, nullptr),
            QDMI_ERROR_INVALIDARGUMENT);
  std::byte storage{};
  auto *fake = reinterpret_cast<PCVL_QDMI_Site>(&storage);
  EXPECT_EQ(site_read(fake, QDMI_SITE_PROPERTY_INDEX)(0, nullptr, nullptr),
            QDMI_ERROR_INVALIDARGUMENT);
  EXPECT_TRUE(runtime->requests.empty());
}

TEST_F(PhotonicDeviceTest, SiteAndHandleArrayBuffersRespectByteSizes) {
  size_t bytes = 0;
  ASSERT_EQ(device_read(QDMI_DEVICE_PROPERTY_SITES)(0, nullptr, &bytes),
            QDMI_SUCCESS);
  ASSERT_EQ(bytes, 2 * sizeof(PCVL_QDMI_Site));
  std::vector<unsigned char> buffer(bytes + 1, 0xA5);
  EXPECT_EQ(device_read(QDMI_DEVICE_PROPERTY_SITES)(bytes - 1, buffer.data(),
                                                    nullptr),
            QDMI_ERROR_INVALIDARGUMENT);
  EXPECT_TRUE(std::all_of(buffer.begin(), buffer.end(),
                          [](unsigned char c) { return c == 0xA5; }));
  EXPECT_EQ(
      device_read(QDMI_DEVICE_PROPERTY_SITES)(bytes, buffer.data(), nullptr),
      QDMI_SUCCESS);
  EXPECT_EQ(buffer.back(), 0xA5);
  const auto values = sites();
  ASSERT_EQ(values.size(), 2U);
  size_t index = 99;
  EXPECT_EQ(site_read(values[0], QDMI_SITE_PROPERTY_INDEX)(sizeof(index) - 1,
                                                           &index, nullptr),
            QDMI_ERROR_INVALIDARGUMENT);
  EXPECT_EQ(index, 99U);
}

TEST_F(PhotonicDeviceTest, OperationsReportOnlyExplicitlyDeclaredFields) {
  const auto rz = operation("rz");
  EXPECT_EQ(
      array<size_t>(operation_read(rz, QDMI_OPERATION_PROPERTY_QUBITSNUM)),
      (std::vector<size_t>{1}));
  EXPECT_EQ(
      array<size_t>(operation_read(rz, QDMI_OPERATION_PROPERTY_PARAMETERSNUM)),
      (std::vector<size_t>{1}));
  EXPECT_EQ(array<double>(operation_read(rz, QDMI_OPERATION_PROPERTY_FIDELITY)),
            (std::vector<double>{0.99}));
  EXPECT_EQ(array<std::uint64_t>(
                operation_read(rz, QDMI_OPERATION_PROPERTY_DURATION)),
            (std::vector<std::uint64_t>{10}));
  bool zoned = true;
  EXPECT_EQ(operation_read(rz, QDMI_OPERATION_PROPERTY_ISZONED)(
                sizeof(zoned), &zoned, nullptr),
            QDMI_SUCCESS);
  EXPECT_FALSE(zoned);
  const auto h = operation("h");
  size_t bytes = 0;
  EXPECT_EQ(
      operation_read(h, QDMI_OPERATION_PROPERTY_FIDELITY)(0, nullptr, &bytes),
      QDMI_ERROR_NOTSUPPORTED);
  EXPECT_EQ(
      operation_read(h, QDMI_OPERATION_PROPERTY_DURATION)(0, nullptr, &bytes),
      QDMI_ERROR_NOTSUPPORTED);
  EXPECT_EQ(operation_read(h, QDMI_OPERATION_PROPERTY_INTERACTIONRADIUS)(
                0, nullptr, &bytes),
            QDMI_ERROR_NOTSUPPORTED);
  EXPECT_TRUE(runtime->requests.empty());
}

TEST_F(PhotonicDeviceTest, OperationTuplesUseStableSiteHandlesInDeclaredOrder) {
  const auto values = sites();
  ASSERT_EQ(values.size(), 2U);
  EXPECT_EQ(array<PCVL_QDMI_Site>(
                operation_read(operation("rz"), QDMI_OPERATION_PROPERTY_SITES)),
            values);
  EXPECT_EQ(array<PCVL_QDMI_Site>(
                operation_read(operation("cx"), QDMI_OPERATION_PROPERTY_SITES)),
            values);
  EXPECT_EQ(array<PCVL_QDMI_Site>(
                operation_read(operation("cz"), QDMI_OPERATION_PROPERTY_SITES)),
            (std::vector<PCVL_QDMI_Site>{values[0], values[1], values[1],
                                         values[0]}));
}

TEST_F(PhotonicDeviceTest, CouplingMapContainsUniqueOrderedTwoQubitTuples) {
  const auto values = sites();
  ASSERT_EQ(values.size(), 2U);
  const auto coupling =
      array<PCVL_QDMI_Site>(device_read(QDMI_DEVICE_PROPERTY_COUPLINGMAP));
  ASSERT_EQ(coupling.size(), 4U);
  const std::set<std::pair<PCVL_QDMI_Site, PCVL_QDMI_Site>> pairs{
      {coupling[0], coupling[1]}, {coupling[2], coupling[3]}};
  EXPECT_EQ(pairs, (std::set<std::pair<PCVL_QDMI_Site, PCVL_QDMI_Site>>{
                       {values[0], values[1]}, {values[1], values[0]}}));
}

TEST_F(PhotonicDeviceTest, DurationUnitAndScaleComeFromProfile) {
  EXPECT_EQ(text(device_read(QDMI_DEVICE_PROPERTY_DURATIONUNIT)), "ns");
  EXPECT_EQ(
      array<double>(device_read(QDMI_DEVICE_PROPERTY_DURATIONSCALEFACTOR)),
      (std::vector<double>{1.0}));
}

TEST_F(PhotonicDeviceTest,
       SiteIndependentOperationPropertiesIgnoreNullArrayCounts) {
  const auto rz = operation("rz");
  size_t arity = 0;
  EXPECT_EQ(PCVL_QDMI_device_session_query_operation_property(
                session, rz, 123, nullptr, 456, nullptr,
                QDMI_OPERATION_PROPERTY_QUBITSNUM, sizeof(arity), &arity,
                nullptr),
            QDMI_SUCCESS);
  EXPECT_EQ(arity, 1U);
}

TEST_F(PhotonicDeviceTest,
       OperationQueriesValidateProvidedTupleArityAndMembership) {
  const auto values = sites();
  ASSERT_EQ(values.size(), 2U);
  const auto cx = operation("cx");
  size_t bytes = 0;
  EXPECT_EQ(PCVL_QDMI_device_session_query_operation_property(
                session, cx, 1, values.data(), 0, nullptr,
                QDMI_OPERATION_PROPERTY_NAME, 0, nullptr, &bytes),
            QDMI_ERROR_INVALIDARGUMENT);
  std::array<PCVL_QDMI_Site, 2> duplicate{values[0], values[0]};
  EXPECT_EQ(PCVL_QDMI_device_session_query_operation_property(
                session, cx, 2, duplicate.data(), 0, nullptr,
                QDMI_OPERATION_PROPERTY_NAME, 0, nullptr, &bytes),
            QDMI_ERROR_INVALIDARGUMENT);
  std::array<PCVL_QDMI_Site, 2> reverse{values[1], values[0]};
  EXPECT_EQ(PCVL_QDMI_device_session_query_operation_property(
                session, cx, 2, reverse.data(), 0, nullptr,
                QDMI_OPERATION_PROPERTY_NAME, 0, nullptr, &bytes),
            QDMI_ERROR_NOTSUPPORTED);
  EXPECT_EQ(PCVL_QDMI_device_session_query_operation_property(
                session, cx, 2, values.data(), 0, nullptr,
                QDMI_OPERATION_PROPERTY_NAME, 0, nullptr, &bytes),
            QDMI_SUCCESS);
}

TEST_F(PhotonicDeviceTest,
       OperationQueriesRejectForeignTupleAndInvalidParameters) {
  const auto values = sites();
  ASSERT_EQ(values.size(), 2U);
  auto *other = configured_session(profile());
  const auto foreign =
      array<PCVL_QDMI_Site>(device_read(other, QDMI_DEVICE_PROPERTY_SITES));
  const auto rz = operation("rz");
  size_t bytes = 0;
  EXPECT_EQ(PCVL_QDMI_device_session_query_operation_property(
                session, rz, 1, foreign.data(), 0, nullptr,
                QDMI_OPERATION_PROPERTY_NAME, 0, nullptr, &bytes),
            QDMI_ERROR_INVALIDARGUMENT);
  double parameter = 0.5;
  EXPECT_EQ(PCVL_QDMI_device_session_query_operation_property(
                session, rz, 1, values.data(), 2, &parameter,
                QDMI_OPERATION_PROPERTY_NAME, 0, nullptr, &bytes),
            QDMI_ERROR_INVALIDARGUMENT);
  for (const double bad : {std::numeric_limits<double>::infinity(),
                           std::numeric_limits<double>::quiet_NaN()}) {
    EXPECT_EQ(PCVL_QDMI_device_session_query_operation_property(
                  session, rz, 1, values.data(), 1, &bad,
                  QDMI_OPERATION_PROPERTY_NAME, 0, nullptr, &bytes),
              QDMI_ERROR_INVALIDARGUMENT);
  }
  EXPECT_EQ(PCVL_QDMI_device_session_query_operation_property(
                session, rz, 1, values.data(), 1, &parameter,
                QDMI_OPERATION_PROPERTY_NAME, 0, nullptr, &bytes),
            QDMI_SUCCESS);
}

TEST_F(PhotonicDeviceTest,
       CountsConvertToSortedHistogramAndNormalizedProbabilities) {
  auto *job = submitted_job();
  finish_with(COUNT_RESULT);
  EXPECT_EQ(text(result_read(job, QDMI_JOB_RESULT_HIST_KEYS)), "01,10");
  EXPECT_EQ(array<size_t>(result_read(job, QDMI_JOB_RESULT_HIST_VALUES)),
            (std::vector<size_t>{2, 3}));
  EXPECT_EQ(
      array<double>(result_read(job, QDMI_JOB_RESULT_PROBABILITIES_DENSE)),
      (std::vector<double>{0, 0.4, 0.6, 0}));
  EXPECT_EQ(text(result_read(job, QDMI_JOB_RESULT_PROBABILITIES_SPARSE_KEYS)),
            "01,10");
  EXPECT_EQ(array<double>(
                result_read(job, QDMI_JOB_RESULT_PROBABILITIES_SPARSE_VALUES)),
            (std::vector<double>{0.4, 0.6}));
  EXPECT_EQ(runtime->requests.size(), 3U);
}

TEST_F(PhotonicDeviceTest, SampleOrderIsPreservedAndHistogramIsAggregated) {
  auto *job = submitted_job();
  finish_with(SAMPLE_RESULT);
  EXPECT_EQ(text(result_read(job, QDMI_JOB_RESULT_SHOTS)), "01,10,01");
  EXPECT_EQ(text(result_read(job, QDMI_JOB_RESULT_HIST_KEYS)), "01,10");
  EXPECT_EQ(array<size_t>(result_read(job, QDMI_JOB_RESULT_HIST_VALUES)),
            (std::vector<size_t>{2, 1}));
}

TEST_F(PhotonicDeviceTest,
       WrappedCloudResultsHaveTheSameConversionAsDirectResults) {
  auto *job = submitted_job();
  finish_with(COUNT_RESULT, true);
  EXPECT_EQ(text(result_read(job, QDMI_JOB_RESULT_HIST_KEYS)), "01,10");
  EXPECT_EQ(array<size_t>(result_read(job, QDMI_JOB_RESULT_HIST_VALUES)),
            (std::vector<size_t>{2, 3}));
  EXPECT_FALSE(text(result_read(job, QDMI_JOB_RESULT_CUSTOM1)).empty());
  EXPECT_EQ(
      Json::parse(text(result_read(job, QDMI_JOB_RESULT_CUSTOM2)))["results"],
      COUNT_RESULT);
}

TEST_F(PhotonicDeviceTest, ProbabilityDistributionDoesNotInventShotsOrCounts) {
  auto *job = submitted_job();
  finish_with(PROB_RESULT);
  EXPECT_EQ(
      array<double>(result_read(job, QDMI_JOB_RESULT_PROBABILITIES_DENSE)),
      (std::vector<double>{0, 0.4, 0.6, 0}));
  for (const auto result : {QDMI_JOB_RESULT_SHOTS, QDMI_JOB_RESULT_HIST_KEYS,
                            QDMI_JOB_RESULT_HIST_VALUES}) {
    size_t bytes = 0;
    EXPECT_EQ(result_read(job, result)(0, nullptr, &bytes),
              QDMI_ERROR_NOTSUPPORTED);
  }
}

TEST_F(PhotonicDeviceTest, ACountHistogramDoesNotInventAnIndividualShotOrder) {
  auto *job = submitted_job();
  finish_with(COUNT_RESULT);
  EXPECT_EQ(text(result_read(job, QDMI_JOB_RESULT_HIST_KEYS)), "01,10");
  size_t bytes = 0;
  EXPECT_EQ(result_read(job, QDMI_JOB_RESULT_SHOTS)(0, nullptr, &bytes),
            QDMI_ERROR_NOTSUPPORTED);
}

TEST_F(PhotonicDeviceTest,
       StandardResultProbesRespectProgramAndJobStateWithoutFetchingData) {
  PCVL_QDMI_Device_Job job = nullptr;
  ASSERT_EQ(PCVL_QDMI_device_session_create_device_job(session, &job),
            QDMI_SUCCESS);
  jobs.push_back(job);
  EXPECT_EQ(result_read(job, QDMI_JOB_RESULT_HIST_KEYS)(0, nullptr, nullptr),
            QDMI_ERROR_OUTOFRANGE);
  const std::string program =
      R"({"pcvl_version":"1.0.0","payload":{"command":"sample_count"}})";
  const size_t size = program.size() + 1;
  const void *input = program.c_str();
  ASSERT_EQ(PCVL_QDMI_device_job_set_programs(
                job, QDMI_PROGRAM_FORMAT_CUSTOM1, 1, &size, &input),
            QDMI_SUCCESS);
  for (const auto result :
       {QDMI_JOB_RESULT_SHOTS, QDMI_JOB_RESULT_HIST_KEYS,
        QDMI_JOB_RESULT_HIST_VALUES, QDMI_JOB_RESULT_PROBABILITIES_DENSE,
        QDMI_JOB_RESULT_PROBABILITIES_SPARSE_KEYS,
        QDMI_JOB_RESULT_PROBABILITIES_SPARSE_VALUES}) {
    EXPECT_EQ(result_read(job, result)(0, nullptr, nullptr), QDMI_ERROR_BADSTATE);
  }
  for (const auto result : {QDMI_JOB_RESULT_STATEVECTOR_DENSE,
                            QDMI_JOB_RESULT_STATEVECTOR_SPARSE_KEYS,
                            QDMI_JOB_RESULT_STATEVECTOR_SPARSE_VALUES}) {
    EXPECT_EQ(result_read(job, result)(0, nullptr, nullptr),
              QDMI_ERROR_NOTSUPPORTED);
  }
  EXPECT_TRUE(runtime->requests.empty());
}

TEST_F(PhotonicDeviceTest,
       MissingProfileLeavesRawResultsAccessibleWithoutInventingMapping) {
  auto *s = unmapped_session();
  auto *job = submitted_job(s);
  finish_with(COUNT_RESULT);
  EXPECT_EQ(text(result_read(job, QDMI_JOB_RESULT_CUSTOM2)), COUNT_RESULT);
  runtime->push(
      200,
      R"({"specs":{"constraints":{"max_mode_count":20},"available_commands":["sample_count"]}})");
  size_t bytes = 0;
  EXPECT_EQ(result_read(job, QDMI_JOB_RESULT_HIST_KEYS)(0, nullptr, &bytes),
            QDMI_ERROR_NOTSUPPORTED);
  EXPECT_EQ(text(result_read(job, QDMI_JOB_RESULT_CUSTOM2)), COUNT_RESULT);
}

TEST_F(PhotonicDeviceTest, NonlogicalPhotonCountsAreNotSilentlyPostselected) {
  auto *job = submitted_job();
  const std::string nonlogical =
      ":PCVL:BSCount:{|1,0,0,1,1,0>=2;|0,0,1,0,1,0>=3}";
  finish_with(nonlogical);
  size_t bytes = 0;
  EXPECT_EQ(result_read(job, QDMI_JOB_RESULT_HIST_KEYS)(0, nullptr, &bytes),
            QDMI_ERROR_NOTSUPPORTED);
  EXPECT_EQ(text(result_read(job, QDMI_JOB_RESULT_CUSTOM2)), nonlogical);
}

TEST_F(PhotonicDeviceTest, WrongAncillaOutcomeIsNotSilentlyRemoved) {
  auto *job = submitted_job();
  const std::string wrong = ":PCVL:BSCount:{|1,0,0,1,0,0>=2}";
  finish_with(wrong);
  size_t bytes = 0;
  EXPECT_EQ(result_read(job, QDMI_JOB_RESULT_HIST_VALUES)(0, nullptr, &bytes),
            QDMI_ERROR_NOTSUPPORTED);
  EXPECT_EQ(text(result_read(job, QDMI_JOB_RESULT_CUSTOM2)), wrong);
}

TEST_F(PhotonicDeviceTest, MalformedStandardResultDoesNotCorruptRawPayload) {
  auto *job = submitted_job();
  const std::string malformed = ":PCVL:BSCount:{broken}";
  finish_with(malformed);
  size_t bytes = 0;
  EXPECT_EQ(result_read(job, QDMI_JOB_RESULT_HIST_KEYS)(0, nullptr, &bytes),
            QDMI_ERROR_FATAL);
  EXPECT_EQ(text(result_read(job, QDMI_JOB_RESULT_CUSTOM2)), malformed);
}

TEST_F(PhotonicDeviceTest, DenseAndHistogramBuffersRejectShortWrites) {
  auto *job = submitted_job();
  finish_with(COUNT_RESULT);
  size_t bytes = 0;
  ASSERT_EQ(
      result_read(job, QDMI_JOB_RESULT_PROBABILITIES_DENSE)(0, nullptr, &bytes),
      QDMI_SUCCESS);
  EXPECT_EQ(bytes, 4 * sizeof(double));
  std::vector<unsigned char> buffer(bytes + 1, 0xA5);
  EXPECT_EQ(result_read(job, QDMI_JOB_RESULT_PROBABILITIES_DENSE)(
                bytes - 1, buffer.data(), nullptr),
            QDMI_ERROR_INVALIDARGUMENT);
  EXPECT_TRUE(std::all_of(buffer.begin(), buffer.end(),
                          [](unsigned char c) { return c == 0xA5; }));
  EXPECT_EQ(result_read(job, QDMI_JOB_RESULT_PROBABILITIES_DENSE)(
                bytes, buffer.data(), nullptr),
            QDMI_SUCCESS);
  EXPECT_EQ(buffer.back(), 0xA5);
  size_t key_bytes = 0;
  ASSERT_EQ(result_read(job, QDMI_JOB_RESULT_HIST_KEYS)(0, nullptr, &key_bytes),
            QDMI_SUCCESS);
  EXPECT_EQ(key_bytes, 6U);
  std::vector<char> keys(key_bytes, '!');
  EXPECT_EQ(result_read(job, QDMI_JOB_RESULT_HIST_KEYS)(key_bytes - 1,
                                                        keys.data(), nullptr),
            QDMI_ERROR_INVALIDARGUMENT);
  EXPECT_TRUE(
      std::all_of(keys.begin(), keys.end(), [](char c) { return c == '!'; }));
}

TEST_F(PhotonicDeviceTest, LogicalCapabilityProbesDoNotFetchUnmappedMetadata) {
  auto *s = unmapped_session();
  for (const auto prop :
       {QDMI_DEVICE_PROPERTY_QUBITSNUM, QDMI_DEVICE_PROPERTY_SITES,
        QDMI_DEVICE_PROPERTY_OPERATIONS, QDMI_DEVICE_PROPERTY_COUPLINGMAP}) {
    EXPECT_EQ(device_read(s, prop)(0, nullptr, nullptr), QDMI_SUCCESS);
  }
  EXPECT_TRUE(runtime->requests.empty());
}

TEST_F(PhotonicDeviceTest, OperationNameAndRailBuffersRejectPartialWrites) {
  const auto rz = operation("rz");
  size_t bytes = 0;
  ASSERT_EQ(
      operation_read(rz, QDMI_OPERATION_PROPERTY_NAME)(0, nullptr, &bytes),
      QDMI_SUCCESS);
  ASSERT_EQ(bytes, 3U);
  std::array<char, 4> name{'!', '!', '!', '!'};
  EXPECT_EQ(operation_read(rz, QDMI_OPERATION_PROPERTY_NAME)(
                bytes - 1, name.data(), nullptr),
            QDMI_ERROR_INVALIDARGUMENT);
  EXPECT_EQ(name, (std::array<char, 4>{'!', '!', '!', '!'}));
  EXPECT_EQ(operation_read(rz, QDMI_OPERATION_PROPERTY_NAME)(bytes, name.data(),
                                                             nullptr),
            QDMI_SUCCESS);
  EXPECT_EQ(name, (std::array<char, 4>{'r', 'z', '\0', '!'}));
  const auto values = sites();
  ASSERT_EQ(values.size(), 2U);
  std::array<size_t, 2> rails{99, 99};
  EXPECT_EQ(site_read(values[0], QDMI_SITE_PROPERTY_CUSTOM1)(
                sizeof(rails) - 1, rails.data(), nullptr),
            QDMI_ERROR_INVALIDARGUMENT);
  EXPECT_EQ(rails, (std::array<size_t, 2>{99, 99}));
}

TEST_F(PhotonicDeviceTest, OptionalDurationMetadataIsNotFabricated) {
  auto value = profile();
  value.erase("duration_unit");
  value.erase("duration_scale_factor");
  for (auto &op : value["operations"]) {
    op.erase("duration");
  }
  auto *s = configured_session(value);
  size_t bytes = 0;
  EXPECT_EQ(
      device_read(s, QDMI_DEVICE_PROPERTY_DURATIONUNIT)(0, nullptr, &bytes),
      QDMI_ERROR_NOTSUPPORTED);
  EXPECT_EQ(device_read(s, QDMI_DEVICE_PROPERTY_DURATIONSCALEFACTOR)(0, nullptr,
                                                                     &bytes),
            QDMI_ERROR_NOTSUPPORTED);
}

TEST_F(PhotonicDeviceTest, ProviderAuthenticationFailureDoesNotPreventRetry) {
  auto *s = unmapped_session();
  size_t bytes = 0;
  runtime->push(403, "{}");
  EXPECT_EQ(device_read(s, QDMI_DEVICE_PROPERTY_SITES)(0, nullptr, &bytes),
            QDMI_ERROR_PERMISSIONDENIED);
  runtime->push(200, Json{{"specs", {{"qdmi", profile()}}}}.dump());
  EXPECT_EQ(
      array<PCVL_QDMI_Site>(device_read(s, QDMI_DEVICE_PROPERTY_SITES)).size(),
      2U);
}

TEST_F(PhotonicDeviceTest,
       JobKeepsItsResolvedProviderMappingAcrossStatusRefresh) {
  auto *s = unmapped_session();
  runtime->push(200, Json{{"specs", {{"qdmi", profile()}}}}.dump());
  EXPECT_EQ(array<size_t>(device_read(s, QDMI_DEVICE_PROPERTY_QUBITSNUM)),
            (std::vector<size_t>{2}));
  auto *job = submitted_job(s);
  auto changed = profile();
  changed["qubits"][1]["modes"] = {1, 0};
  runtime->push(
      200,
      Json{{"status", "available"}, {"specs", {{"qdmi", changed}}}}.dump());
  QDMI_Device_Status status = QDMI_DEVICE_STATUS_OFFLINE;
  ASSERT_EQ(device_read(s, QDMI_DEVICE_PROPERTY_STATUS)(sizeof(status), &status,
                                                        nullptr),
            QDMI_SUCCESS);
  finish_with(COUNT_RESULT);
  EXPECT_EQ(text(result_read(job, QDMI_JOB_RESULT_HIST_KEYS)), "01,10");
}

TEST_F(PhotonicDeviceTest, StandardResultsStillRequireActualCompletedJob) {
  auto *job = submitted_job();
  runtime->push(200, R"({"status":"running"})");
  size_t bytes = 0;
  EXPECT_EQ(result_read(job, QDMI_JOB_RESULT_HIST_KEYS)(0, nullptr, &bytes),
            QDMI_ERROR_BADSTATE);
  EXPECT_EQ(runtime->requests.size(), 2U);
}

TEST_F(PhotonicDeviceTest, UnknownResultEncodingDoesNotHideAvailableRawResult) {
  auto *job = submitted_job();
  const std::string unknown = ":PCVL:FutureRepresentation:anything";
  finish_with(unknown);
  size_t bytes = 0;
  EXPECT_EQ(
      result_read(job, QDMI_JOB_RESULT_PROBABILITIES_DENSE)(0, nullptr, &bytes),
      QDMI_ERROR_NOTSUPPORTED);
  EXPECT_EQ(text(result_read(job, QDMI_JOB_RESULT_CUSTOM2)), unknown);
}

TEST_F(PhotonicDeviceTest,
       FirstStandardResultResolvesProviderProfileBeforeResultDownload) {
  auto *s = unmapped_session();
  auto *job = submitted_job(s);
  runtime->push(200, R"({"status":"success"})");
  runtime->push(200, Json{{"specs", {{"qdmi", profile()}}}}.dump());
  runtime->push(200, Json{{"results", COUNT_RESULT}}.dump());
  EXPECT_EQ(text(result_read(job, QDMI_JOB_RESULT_HIST_KEYS)), "01,10");
  ASSERT_EQ(runtime->requests.size(), 4U);
  EXPECT_EQ(runtime->requests[2].url,
            "https://photonic.invalid/api/platforms/sim%3Adevice/processor");
  EXPECT_EQ(runtime->requests[3].url,
            "https://photonic.invalid/api/job/result/photonic-job");
  EXPECT_EQ(array<size_t>(result_read(job, QDMI_JOB_RESULT_HIST_VALUES)),
            (std::vector<size_t>{2, 3}));
  EXPECT_EQ(runtime->requests.size(), 4U);
}

TEST_F(PhotonicDeviceTest,
       FailedConversionKeepsRawDataAndRetriesOnlyTheNextStandardRead) {
  auto *job = submitted_job();
  const std::string malformed = ":PCVL:BSCount:{broken}";
  finish_with(malformed);
  size_t bytes = 0;
  EXPECT_EQ(result_read(job, QDMI_JOB_RESULT_HIST_KEYS)(0, nullptr, &bytes),
            QDMI_ERROR_FATAL);
  const auto requests = runtime->requests.size();
  EXPECT_EQ(text(result_read(job, QDMI_JOB_RESULT_CUSTOM2)), malformed);
  EXPECT_EQ(
      Json::parse(text(result_read(job, QDMI_JOB_RESULT_CUSTOM1)))["results"],
      malformed);
  EXPECT_EQ(runtime->requests.size(), requests);
  runtime->push(200, Json{{"results", COUNT_RESULT}}.dump());
  EXPECT_EQ(text(result_read(job, QDMI_JOB_RESULT_HIST_KEYS)), "01,10");
  EXPECT_EQ(array<size_t>(result_read(job, QDMI_JOB_RESULT_HIST_VALUES)),
            (std::vector<size_t>{2, 3}));
  EXPECT_EQ(text(result_read(job, QDMI_JOB_RESULT_CUSTOM2)), COUNT_RESULT);
  EXPECT_EQ(runtime->requests.size(), requests + 1);
}

} // namespace

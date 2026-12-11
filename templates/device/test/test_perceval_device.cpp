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

#include "pcvl_qdmi/conformance.hpp"
#include "pcvl_qdmi/device.h"
#include "runtime.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <deque>
#include <functional>
#include <gtest/gtest.h>
#include <limits>
#include <memory>
#include <new>
#include <nlohmann/json.hpp>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {
using namespace std::chrono_literals;
using Json = nlohmann::json;

// No socket is ever opened: each response and elapsed interval is controlled
// here.
class FakeRuntime final : public pcvl::Runtime {
public:
  struct Reply {
    pcvl::HttpResponse response;
    std::chrono::milliseconds elapsed{0};
  };
  std::deque<Reply> replies;
  std::vector<pcvl::HttpRequest> requests;
  std::vector<std::chrono::milliseconds> sleeps;
  std::optional<Reply> repeated_reply;
  pcvl::Clock::time_point time{};
  bool fail_allocation = false;
  bool fail_unexpectedly = false;

  void push(long status, std::string body,
            std::chrono::milliseconds elapsed = 0ms) {
    replies.push_back(
        {{pcvl::TransportError::None, status, std::move(body)}, elapsed});
  }
  void transport_error(pcvl::TransportError error,
                       std::chrono::milliseconds elapsed = 0ms) {
    replies.push_back({{error, 0, {}}, elapsed});
  }
  pcvl::HttpResponse request(const pcvl::HttpRequest &req) override {
    requests.push_back(req);
    if (std::exchange(fail_allocation, false)) {
      throw std::bad_alloc();
    }
    if (std::exchange(fail_unexpectedly, false)) {
      throw std::runtime_error("simulated transport exception");
    }
    EXPECT_GT(req.timeout.count(), 0);
    Reply reply;
    if (!replies.empty()) {
      reply = std::move(replies.front());
      replies.pop_front();
    } else if (repeated_reply) {
      reply = *repeated_reply;
    } else {
      ADD_FAILURE() << "Unexpected HTTP request: " << req.method << " "
                    << req.url;
      return {pcvl::TransportError::Failure, 0, {}};
    }
    time += std::min(reply.elapsed, req.timeout);
    if (reply.elapsed > req.timeout) {
      return {pcvl::TransportError::Timeout, 0, {}};
    }
    return reply.response;
  }
  pcvl::Clock::time_point now() const override { return time; }
  void sleep_for(std::chrono::milliseconds delay) override {
    EXPECT_GT(delay.count(), 0);
    sleeps.push_back(delay);
    time += delay;
  }
};

const std::string PROGRAM =
    R"({"pcvl_version":"1.0.0","payload":{"command":"sample_count","max_shots":1000},"job_name":"test"})";
const std::string PLATFORM =
    R"({"status":"available","specs":{"specific_circuit":{"name":"chip"},"architecture":{"modes":6}},"perfs":{"fidelity":0.98}})";

class PercevalDeviceTest : public ::testing::Test {
protected:
  std::shared_ptr<FakeRuntime> runtime = std::make_shared<FakeRuntime>();
  std::vector<PCVL_QDMI_Device_Session> sessions;
  std::vector<PCVL_QDMI_Device_Job> jobs;
  PCVL_QDMI_Device_Session session = nullptr;

  void SetUp() override {
    pcvl::set_runtime_for_testing(runtime);
    ASSERT_EQ(PCVL_QDMI_device_initialize(), QDMI_SUCCESS);
    session = new_session();
    ASSERT_NE(session, nullptr);
    ASSERT_EQ(PCVL_QDMI_device_session_init(session), QDMI_SUCCESS);
    ASSERT_TRUE(runtime->requests.empty());
  }
  void TearDown() override {
    for (auto *job : jobs) {
      PCVL_QDMI_device_job_free(job);
    }
    for (auto *s : sessions) {
      PCVL_QDMI_device_session_free(s);
    }
    EXPECT_EQ(PCVL_QDMI_device_finalize(), QDMI_SUCCESS);
    EXPECT_TRUE(runtime->replies.empty())
        << "A planned response was not consumed";
    pcvl::set_runtime_for_testing(nullptr);
  }
  PCVL_QDMI_Device_Session alloc_session() {
    PCVL_QDMI_Device_Session value = nullptr;
    EXPECT_EQ(PCVL_QDMI_device_session_alloc(&value), QDMI_SUCCESS);
    if (value != nullptr) {
      sessions.push_back(value);
    }
    return value;
  }
  static int set_string(PCVL_QDMI_Device_Session s,
                        QDMI_Device_Session_Parameter param,
                        const std::string &value) {
    return PCVL_QDMI_device_session_set_parameter(s, param, value.size(),
                                                  value.data());
  }
  PCVL_QDMI_Device_Session
  new_session(const std::string &platform = "sim:ascella",
              const std::string &token = "test-token") {
    auto *s = alloc_session();
    EXPECT_EQ(set_string(s, QDMI_DEVICE_SESSION_PARAMETER_BASEURL,
                         "https://example.invalid/root/"),
              QDMI_SUCCESS);
    EXPECT_EQ(set_string(s, QDMI_DEVICE_SESSION_PARAMETER_TOKEN, token),
              QDMI_SUCCESS);
    EXPECT_EQ(set_string(s, QDMI_DEVICE_SESSION_PARAMETER_CUSTOM1, platform),
              QDMI_SUCCESS);
    return s;
  }
  PCVL_QDMI_Device_Job new_job(PCVL_QDMI_Device_Session s = nullptr) {
    PCVL_QDMI_Device_Job value = nullptr;
    EXPECT_EQ(PCVL_QDMI_device_session_create_device_job(
                  s == nullptr ? session : s, &value),
              QDMI_SUCCESS);
    if (value != nullptr) {
      jobs.push_back(value);
    }
    return value;
  }
  static int set_program(PCVL_QDMI_Device_Job job,
                         const std::string &program = PROGRAM) {
    const size_t size = program.size() + 1;
    const void *input = program.c_str();
    return PCVL_QDMI_device_job_set_programs(
        job, QDMI_PROGRAM_FORMAT_CUSTOM1, 1, &size, &input);
  }
  PCVL_QDMI_Device_Job submitted_job(const std::string &id = "job-123") {
    auto *job = new_job();
    EXPECT_EQ(set_program(job), QDMI_SUCCESS);
    runtime->push(201, Json{{"job_id", id}}.dump());
    EXPECT_EQ(PCVL_QDMI_device_job_submit(job), QDMI_SUCCESS);
    return job;
  }
  static int request_results(PCVL_QDMI_Device_Job job, QDMI_Job_Result result) {
    size_t size = 0;
    return PCVL_QDMI_device_job_get_results(job, 0, result, 0, nullptr, &size);
  }
  static int request_device_property(PCVL_QDMI_Device_Session s,
                                     QDMI_Device_Property prop) {
    size_t size = 0;
    return PCVL_QDMI_device_session_query_device_property(s, prop, 0, nullptr,
                                                          &size);
  }
  using Reader = std::function<int(size_t, void *, size_t *)>;
  static std::string read_string(const Reader &read) {
    size_t size = 0;
    const auto status = read(0, nullptr, &size);
    EXPECT_EQ(status, QDMI_SUCCESS);
    if (status != QDMI_SUCCESS || size == 0) {
      return {};
    }
    std::vector<char> value(size, '!');
    EXPECT_EQ(read(value.size(), value.data(), nullptr), QDMI_SUCCESS);
    EXPECT_EQ(value.back(), '\0');
    return {value.data(), value.size() - 1};
  }
  static std::string job_property(PCVL_QDMI_Device_Job job,
                                  QDMI_Device_Job_Property prop) {
    return read_string([=](size_t size, void *value, size_t *size_ret) {
      return PCVL_QDMI_device_job_query_property(job, prop, size, value,
                                                 size_ret);
    });
  }
  static std::string read_program(PCVL_QDMI_Device_Job job) {
    return read_string([=](size_t size, void *value, size_t *size_ret) {
      return PCVL_QDMI_device_job_get_program(job, 0, size, value, size_ret);
    });
  }
  static std::string device_property(PCVL_QDMI_Device_Session s,
                                     QDMI_Device_Property prop) {
    return read_string([=](size_t size, void *value, size_t *size_ret) {
      return PCVL_QDMI_device_session_query_device_property(s, prop, size,
                                                            value, size_ret);
    });
  }
  static std::string results(PCVL_QDMI_Device_Job job, QDMI_Job_Result result) {
    return read_string([=](size_t size, void *value, size_t *size_ret) {
      return PCVL_QDMI_device_job_get_results(job, 0, result, size, value,
                                              size_ret);
    });
  }
};

TEST_F(PercevalDeviceTest, NullHandlesAndInvalidEnumsAreRejectedLocally) {
  EXPECT_EQ(PCVL_QDMI_device_session_alloc(nullptr),
            QDMI_ERROR_INVALIDARGUMENT);
  EXPECT_EQ(PCVL_QDMI_device_session_init(nullptr), QDMI_ERROR_INVALIDARGUMENT);
  EXPECT_EQ(PCVL_QDMI_device_session_set_parameter(
                nullptr, QDMI_DEVICE_SESSION_PARAMETER_TOKEN, 0, nullptr),
            QDMI_ERROR_INVALIDARGUMENT);
  EXPECT_EQ(PCVL_QDMI_device_session_set_parameter(
                session, QDMI_DEVICE_SESSION_PARAMETER_MAX, 0, nullptr),
            QDMI_ERROR_INVALIDARGUMENT);
  EXPECT_EQ(PCVL_QDMI_device_session_create_device_job(nullptr, nullptr),
            QDMI_ERROR_INVALIDARGUMENT);
  EXPECT_EQ(PCVL_QDMI_device_session_create_device_job(session, nullptr),
            QDMI_ERROR_INVALIDARGUMENT);
  EXPECT_EQ(PCVL_QDMI_device_job_set_parameter(
                nullptr, QDMI_DEVICE_JOB_PARAMETER_SHOTSNUM, 0, nullptr),
            QDMI_ERROR_INVALIDARGUMENT);
  EXPECT_EQ(PCVL_QDMI_device_job_submit(nullptr), QDMI_ERROR_INVALIDARGUMENT);
  EXPECT_EQ(PCVL_QDMI_device_job_cancel(nullptr), QDMI_ERROR_INVALIDARGUMENT);
  EXPECT_EQ(PCVL_QDMI_device_job_check(nullptr, nullptr),
            QDMI_ERROR_INVALIDARGUMENT);
  EXPECT_EQ(PCVL_QDMI_device_job_wait(nullptr, 0), QDMI_ERROR_INVALIDARGUMENT);
  EXPECT_EQ(PCVL_QDMI_device_job_get_results(nullptr, 0, QDMI_JOB_RESULT_CUSTOM1,
                                             0, nullptr, nullptr),
            QDMI_ERROR_INVALIDARGUMENT);
  EXPECT_EQ(PCVL_QDMI_device_session_query_device_property(
                nullptr, QDMI_DEVICE_PROPERTY_NAME, 0, nullptr, nullptr),
            QDMI_ERROR_INVALIDARGUMENT);
  auto *job = new_job();
  EXPECT_EQ(PCVL_QDMI_device_job_set_parameter(
                job, QDMI_DEVICE_JOB_PARAMETER_MAX, 0, nullptr),
            QDMI_ERROR_INVALIDARGUMENT);
  EXPECT_EQ(PCVL_QDMI_device_job_query_property(
                job, QDMI_DEVICE_JOB_PROPERTY_MAX, 0, nullptr, nullptr),
            QDMI_ERROR_INVALIDARGUMENT);
  EXPECT_EQ(PCVL_QDMI_device_job_get_results(job, 0, QDMI_JOB_RESULT_MAX, 0,
                                             nullptr, nullptr),
            QDMI_ERROR_INVALIDARGUMENT);
  EXPECT_TRUE(runtime->requests.empty());
  PCVL_QDMI_device_job_free(nullptr);
  PCVL_QDMI_device_session_free(nullptr);
}

TEST_F(PercevalDeviceTest, InitializationRequiresAllConfiguration) {
  auto *s = alloc_session();
  EXPECT_EQ(PCVL_QDMI_device_session_init(s), QDMI_ERROR_PERMISSIONDENIED);
  EXPECT_EQ(set_string(s, QDMI_DEVICE_SESSION_PARAMETER_TOKEN, "token"),
            QDMI_SUCCESS);
  EXPECT_EQ(PCVL_QDMI_device_session_init(s), QDMI_ERROR_BADSTATE);
  EXPECT_EQ(set_string(s, QDMI_DEVICE_SESSION_PARAMETER_BASEURL,
                       "http://localhost:9999"),
            QDMI_SUCCESS);
  EXPECT_EQ(PCVL_QDMI_device_session_init(s), QDMI_ERROR_BADSTATE);
  EXPECT_EQ(set_string(s, QDMI_DEVICE_SESSION_PARAMETER_CUSTOM1, "sim:test"),
            QDMI_SUCCESS);
  EXPECT_EQ(PCVL_QDMI_device_session_init(s), QDMI_SUCCESS);
  EXPECT_EQ(PCVL_QDMI_device_session_init(s), QDMI_ERROR_BADSTATE);
  EXPECT_TRUE(runtime->requests.empty());
}

TEST_F(PercevalDeviceTest, SessionAndJobSupportProbesDoNotMutateState) {
  for (const auto param : {QDMI_DEVICE_SESSION_PARAMETER_BASEURL,
                           QDMI_DEVICE_SESSION_PARAMETER_TOKEN,
                           QDMI_DEVICE_SESSION_PARAMETER_CUSTOM1}) {
    EXPECT_EQ(
        PCVL_QDMI_device_session_set_parameter(session, param, 0, nullptr),
        QDMI_SUCCESS);
  }
  EXPECT_EQ(PCVL_QDMI_device_session_set_parameter(
                session, QDMI_DEVICE_SESSION_PARAMETER_AUTHFILE, 0, nullptr),
            QDMI_ERROR_NOTSUPPORTED);
  EXPECT_EQ(set_string(session, QDMI_DEVICE_SESSION_PARAMETER_TOKEN, "other"),
            QDMI_ERROR_BADSTATE);
  auto *job = new_job();
  EXPECT_EQ(PCVL_QDMI_device_job_set_parameter(
                job, QDMI_DEVICE_JOB_PARAMETER_SHOTSNUM, 0, nullptr),
            QDMI_SUCCESS);
  EXPECT_EQ(PCVL_QDMI_device_job_set_programs(
                job, QDMI_PROGRAM_FORMAT_CUSTOM1, 1, nullptr, nullptr),
            QDMI_SUCCESS);
  EXPECT_EQ(PCVL_QDMI_device_job_set_parameter(
                job, QDMI_DEVICE_JOB_PARAMETER_CUSTOM1, 0, nullptr),
            QDMI_ERROR_NOTSUPPORTED);
  EXPECT_EQ(PCVL_QDMI_device_job_submit(job), QDMI_ERROR_BADSTATE);
  EXPECT_TRUE(runtime->requests.empty());
}

TEST_F(PercevalDeviceTest, SessionRejectsEmptyStringsAndInvalidBaseUrls) {
  auto *s = alloc_session();
  EXPECT_EQ(set_string(s, QDMI_DEVICE_SESSION_PARAMETER_CUSTOM1,
                       std::string(1, static_cast<char>(0xff))),
            QDMI_ERROR_INVALIDARGUMENT);
  for (const auto param : {QDMI_DEVICE_SESSION_PARAMETER_BASEURL,
                           QDMI_DEVICE_SESSION_PARAMETER_TOKEN,
                           QDMI_DEVICE_SESSION_PARAMETER_CUSTOM1}) {
    EXPECT_EQ(set_string(s, param, ""), QDMI_ERROR_INVALIDARGUMENT);
    const std::string nul("a\0b", 3);
    EXPECT_EQ(set_string(s, param, nul), QDMI_ERROR_INVALIDARGUMENT);
  }
  for (const std::string url :
       {"file:///tmp/foo", "ftp://example.invalid",
        "https://user:password@example.invalid",
        "https://example.invalid/path?x=y", "https://example.invalid/#section",
        "not-a-url"}) {
    SCOPED_TRACE(url);
    EXPECT_EQ(set_string(s, QDMI_DEVICE_SESSION_PARAMETER_BASEURL, url),
              QDMI_ERROR_INVALIDARGUMENT);
  }
  EXPECT_TRUE(runtime->requests.empty());
}

TEST_F(PercevalDeviceTest, ConfigurationAcceptsOneTrailingNul) {
  auto *s = alloc_session();
  const std::string url = "https://example.invalid";
  const std::string token = "secret";
  const std::string platform = "sim:alice";
  EXPECT_EQ(PCVL_QDMI_device_session_set_parameter(
                s, QDMI_DEVICE_SESSION_PARAMETER_BASEURL, url.size() + 1,
                url.c_str()),
            QDMI_SUCCESS);
  EXPECT_EQ(PCVL_QDMI_device_session_set_parameter(
                s, QDMI_DEVICE_SESSION_PARAMETER_TOKEN, token.size() + 1,
                token.c_str()),
            QDMI_SUCCESS);
  EXPECT_EQ(PCVL_QDMI_device_session_set_parameter(
                s, QDMI_DEVICE_SESSION_PARAMETER_CUSTOM1, platform.size() + 1,
                platform.c_str()),
            QDMI_SUCCESS);
  EXPECT_EQ(PCVL_QDMI_device_session_init(s), QDMI_SUCCESS);
  EXPECT_EQ(device_property(s, QDMI_DEVICE_PROPERTY_NAME), platform);
}

TEST_F(PercevalDeviceTest, QueriesAndJobCreationRequireInitializedSession) {
  auto *s = alloc_session();
  PCVL_QDMI_Device_Job job = nullptr;
  EXPECT_EQ(PCVL_QDMI_device_session_create_device_job(s, &job),
            QDMI_ERROR_BADSTATE);
  EXPECT_EQ(PCVL_QDMI_device_session_query_device_property(
                s, QDMI_DEVICE_PROPERTY_NAME, 0, nullptr, nullptr),
            QDMI_ERROR_BADSTATE);
  EXPECT_TRUE(runtime->requests.empty());
}

TEST_F(PercevalDeviceTest, SingleProgramFormatAndScalarSizesAreValidated) {
  auto *job = new_job();
  const void *input = PROGRAM.c_str();
  const auto unterminated_size = PROGRAM.size();
  EXPECT_EQ(PCVL_QDMI_device_job_set_programs(
                job, QDMI_PROGRAM_FORMAT_CUSTOM1, 1, &unterminated_size,
                &input),
            QDMI_ERROR_INVALIDARGUMENT);
  EXPECT_EQ(PCVL_QDMI_device_job_set_programs(
                job, QDMI_PROGRAM_FORMAT_QASM2, 1, nullptr, nullptr),
            QDMI_ERROR_NOTSUPPORTED);
  const auto size = PROGRAM.size() + 1;
  const size_t sizes[]{size, size};
  const void *const programs[]{input, input};
  EXPECT_EQ(PCVL_QDMI_device_job_set_programs(
                job, QDMI_PROGRAM_FORMAT_CUSTOM1, 2, sizes, programs),
            QDMI_ERROR_NOTSUPPORTED);
  EXPECT_EQ(PCVL_QDMI_device_job_set_programs(
                job, QDMI_PROGRAM_FORMAT_CUSTOM1, 2, nullptr, nullptr),
            QDMI_ERROR_NOTSUPPORTED);
  EXPECT_EQ(PCVL_QDMI_device_job_set_programs(
                job, QDMI_PROGRAM_FORMAT_CUSTOM1, 0, nullptr, nullptr),
            QDMI_ERROR_INVALIDARGUMENT);
  size_t shots = 0;
  EXPECT_EQ(PCVL_QDMI_device_job_set_parameter(
                job, QDMI_DEVICE_JOB_PARAMETER_SHOTSNUM, sizeof(shots), &shots),
            QDMI_ERROR_INVALIDARGUMENT);
  shots = 20;
  EXPECT_EQ(
      PCVL_QDMI_device_job_set_parameter(
          job, QDMI_DEVICE_JOB_PARAMETER_SHOTSNUM, sizeof(shots) - 1, &shots),
      QDMI_ERROR_INVALIDARGUMENT);
  EXPECT_EQ(
      PCVL_QDMI_device_job_set_parameter(
          job, QDMI_DEVICE_JOB_PARAMETER_SHOTSNUM, sizeof(shots) + 1, &shots),
      QDMI_ERROR_INVALIDARGUMENT);
}

TEST_F(PercevalDeviceTest, ProgramRequiresValidScopedJsonFields) {
  auto *job = new_job();
  for (
      const std::string value :
      {"",
       "not-json",
       "{}",
       "[]",
       "null",
       "42",
       R"({"pcvl_version":"1","payload":{}})",
       R"({"pcvl_version":"","payload":{"command":"sample_count"}})",
       R"({"pcvl_version":1,"payload":{"command":"sample_count"}})",
       R"({"pcvl_version":"1","payload":[]})",
       R"({"pcvl_version":"1","payload":{"command":""}})",
       R"({"pcvl_version":"1","payload":{"command":3}})",
       R"({"other":{"pcvl_version":"1","command":"sample_count"},"payload":{}})",
       R"({"pcvl_version":"1","payload":{"command":"sample_count"},"platform_id":"x"})",
       R"({"pcvl_version":"1","payload":{"command":"sample_count"},"platform_name":"other"})",
       R"({"pcvl_version":"1","payload":{"command":"sample_count","max_shots":0}})",
       R"({"pcvl_version":"1","payload":{"command":"sample_count","max_shots":-1}})",
       R"({"pcvl_version":"1","payload":{"command":"sample_count","max_samples":1.5}})",
       R"({"pcvl_version":"1","payload":{"command":"sample_count","max_samples":true}})",
       R"({"pcvl_version":"1","payload":{"command":"sample_count","max_shots":"12"}})",
       R"({"pcvl_version":"1","payload":{"command":"sam\u0000ple"}})"}) {
    SCOPED_TRACE(value);
    EXPECT_EQ(set_program(job, value), QDMI_ERROR_INVALIDARGUMENT);
  }
  EXPECT_EQ(PCVL_QDMI_device_job_submit(job), QDMI_ERROR_BADSTATE);
  EXPECT_TRUE(runtime->requests.empty());
}

TEST_F(PercevalDeviceTest,
       ProgramNormalizationPreservesUnknownFieldsAndUnicode) {
  auto *job = new_job();
  std::string program =
      R"({"pcvl_version":"1.0.0","payload":{"command":"sample_count","circuit":"mémoire \"α\" \\ test","max_samples":2},"extra":{"command":"wrong","nested":[{"text":"ok"}]},"job_name":"光子"})";
  ASSERT_EQ(set_program(job, program), QDMI_SUCCESS);
  EXPECT_EQ(read_program(job), program);
  runtime->push(201, R"({"job_id":"unicode"})");
  ASSERT_EQ(PCVL_QDMI_device_job_submit(job), QDMI_SUCCESS);
  ASSERT_TRUE(runtime->requests.back().body.has_value());
  const auto normalized = Json::parse(*runtime->requests.back().body);
  EXPECT_EQ(normalized["platform_name"], "sim:ascella");
  EXPECT_EQ(normalized["payload"]["command"], "sample_count");
  EXPECT_EQ(normalized["payload"]["circuit"], "mémoire \"α\" \\ test");
  EXPECT_EQ(normalized["extra"]["nested"][0]["text"], "ok");
  EXPECT_EQ(normalized["job_name"], "光子");
  EXPECT_EQ(normalized["payload"]["max_samples"], 2);
}

TEST_F(PercevalDeviceTest,
       ProgramRejectsMalformedReplacementWithoutLosingPreviousValue) {
  auto *job = new_job();
  ASSERT_EQ(set_program(job), QDMI_SUCCESS);
  const auto before = read_program(job);
  EXPECT_EQ(set_program(job, "{"), QDMI_ERROR_INVALIDARGUMENT);
  EXPECT_EQ(read_program(job), before);
  runtime->push(201, R"({"job_id":"unchanged"})");
  ASSERT_EQ(PCVL_QDMI_device_job_submit(job), QDMI_SUCCESS);
  ASSERT_TRUE(runtime->requests.back().body.has_value());
  const auto submitted = Json::parse(*runtime->requests.back().body);
  EXPECT_EQ(submitted["job_name"], "test");
}

TEST_F(PercevalDeviceTest, ShotsOverrideIsIndependentOfSetterOrder) {
  const size_t shots = 37;
  for (const bool shots_first : {false, true}) {
    auto *job = new_job();
    if (!shots_first) {
      ASSERT_EQ(set_program(job), QDMI_SUCCESS);
    }
    ASSERT_EQ(
        PCVL_QDMI_device_job_set_parameter(
            job, QDMI_DEVICE_JOB_PARAMETER_SHOTSNUM, sizeof(shots), &shots),
        QDMI_SUCCESS);
    if (shots_first) {
      ASSERT_EQ(set_program(job), QDMI_SUCCESS);
    }
    EXPECT_EQ(read_program(job), PROGRAM);
    size_t actual = 0;
    size_t size = 0;
    EXPECT_EQ(PCVL_QDMI_device_job_query_property(
                  job, QDMI_DEVICE_JOB_PROPERTY_SHOTSNUM, sizeof(actual),
                  &actual, &size),
              QDMI_SUCCESS);
    EXPECT_EQ(actual, shots);
    EXPECT_EQ(size, sizeof(shots));
    runtime->push(200, R"({"job_id":"shots"})");
    ASSERT_EQ(PCVL_QDMI_device_job_submit(job), QDMI_SUCCESS);
    ASSERT_TRUE(runtime->requests.back().body.has_value());
    EXPECT_EQ(
        Json::parse(*runtime->requests.back().body)["payload"]["max_shots"],
        shots);
  }
}

TEST_F(PercevalDeviceTest, ShotsPropertyReflectsProgramAndReportsAbsence) {
  auto *job = new_job();
  size_t size = 0;
  EXPECT_EQ(PCVL_QDMI_device_job_query_property(
                job, QDMI_DEVICE_JOB_PROPERTY_SHOTSNUM, 0, nullptr, &size),
            QDMI_ERROR_NOTSUPPORTED);
  ASSERT_EQ(set_program(job), QDMI_SUCCESS);
  size_t shots = 0;
  EXPECT_EQ(PCVL_QDMI_device_job_query_property(
                job, QDMI_DEVICE_JOB_PROPERTY_SHOTSNUM, sizeof(shots), &shots,
                nullptr),
            QDMI_SUCCESS);
  EXPECT_EQ(shots, 1000U);
}

TEST_F(PercevalDeviceTest, SubmitUsesEffectiveJsonAndScopedJobId) {
  auto *job = new_job();
  ASSERT_EQ(set_program(job), QDMI_SUCCESS);
  runtime->push(202,
                R"({"other":{"job_id":"nested-wrong"},"job_id":"réel/id ?"})");
  ASSERT_EQ(PCVL_QDMI_device_job_submit(job), QDMI_SUCCESS);
  ASSERT_EQ(runtime->requests.size(), 1U);
  EXPECT_EQ(runtime->requests[0].method, "POST");
  EXPECT_EQ(runtime->requests[0].url, "https://example.invalid/root/api/job");
  EXPECT_EQ(runtime->requests[0].token, "test-token");
  ASSERT_TRUE(runtime->requests[0].body.has_value());
  EXPECT_EQ(Json::parse(*runtime->requests[0].body)["platform_name"],
            "sim:ascella");
  EXPECT_EQ(job_property(job, QDMI_DEVICE_JOB_PROPERTY_ID), "réel/id ?");
  EXPECT_EQ(PCVL_QDMI_device_job_submit(job), QDMI_ERROR_BADSTATE);
  EXPECT_EQ(set_program(job), QDMI_ERROR_BADSTATE);
  EXPECT_EQ(PCVL_QDMI_device_job_set_programs(
                job, QDMI_PROGRAM_FORMAT_CUSTOM1, 1, nullptr, nullptr),
            QDMI_ERROR_BADSTATE);
}

TEST_F(PercevalDeviceTest, SubmissionAcceptsSuccessfulHttpCodes) {
  for (const long code : {200L, 201L, 202L}) {
    auto *job = new_job();
    ASSERT_EQ(set_program(job), QDMI_SUCCESS);
    runtime->push(code, R"({"job_id":"ok"})");
    EXPECT_EQ(PCVL_QDMI_device_job_submit(job), QDMI_SUCCESS);
  }
}

TEST_F(PercevalDeviceTest, SubmissionRejectsMalformedOrMissingJobId) {
  for (const std::string body :
       {"{", "[]", "{}", R"({"job_id":3})", R"({"job_id":""})",
        R"({"nested":{"job_id":"wrong"}})", R"({"job_id":"a\u0000b"})"}) {
    SCOPED_TRACE(body);
    auto *job = new_job();
    ASSERT_EQ(set_program(job), QDMI_SUCCESS);
    runtime->push(200, body);
    EXPECT_EQ(PCVL_QDMI_device_job_submit(job), QDMI_ERROR_FATAL);
  }
}

TEST_F(PercevalDeviceTest,
       HttpAndTransportErrorsAreMappedWithoutAcceptingJobs) {
  for (const long code : {401L, 403L, 429L, 500L, 503L}) {
    auto *job = new_job();
    ASSERT_EQ(set_program(job), QDMI_SUCCESS);
    runtime->push(code, R"({"job_id":"must-not-be-accepted"})");
    EXPECT_EQ(PCVL_QDMI_device_job_submit(job),
              code == 401 || code == 403 ? QDMI_ERROR_PERMISSIONDENIED
                                         : QDMI_ERROR_FATAL);
  }
  for (const auto error :
       {pcvl::TransportError::Timeout, pcvl::TransportError::Failure}) {
    auto *job = new_job();
    ASSERT_EQ(set_program(job), QDMI_SUCCESS);
    runtime->transport_error(error);
    EXPECT_EQ(PCVL_QDMI_device_job_submit(job),
              error == pcvl::TransportError::Timeout ? QDMI_ERROR_TIMEOUT
                                                     : QDMI_ERROR_FATAL);
  }
}

TEST_F(PercevalDeviceTest, CreatedJobsCanBeCheckedWithoutHttp) {
  auto *job = new_job();
  QDMI_Job_Status status = QDMI_JOB_STATUS_FAILED;
  EXPECT_EQ(PCVL_QDMI_device_job_check(job, &status), QDMI_SUCCESS);
  EXPECT_EQ(status, QDMI_JOB_STATUS_CREATED);
  EXPECT_EQ(PCVL_QDMI_device_job_check(job, nullptr),
            QDMI_ERROR_INVALIDARGUMENT);
  EXPECT_TRUE(runtime->requests.empty());
}

TEST_F(PercevalDeviceTest, JobStatusMappingAndTerminalCaching) {
  for (const auto &[remote, expected] :
       std::vector<std::pair<std::string, QDMI_Job_Status>>{
           {"waiting", QDMI_JOB_STATUS_QUEUED},
           {"running", QDMI_JOB_STATUS_RUNNING},
           {"suspended", QDMI_JOB_STATUS_RUNNING},
           {"cancel_requested", QDMI_JOB_STATUS_RUNNING},
           {"success", QDMI_JOB_STATUS_DONE},
           {"completed", QDMI_JOB_STATUS_DONE},
           {"canceled", QDMI_JOB_STATUS_CANCELED},
           {"error", QDMI_JOB_STATUS_FAILED}}) {
    SCOPED_TRACE(remote);
    auto *job = submitted_job();
    runtime->push(200, Json{{"status", remote}}.dump());
    QDMI_Job_Status actual = QDMI_JOB_STATUS_CREATED;
    EXPECT_EQ(PCVL_QDMI_device_job_check(job, &actual), QDMI_SUCCESS);
    EXPECT_EQ(actual, expected);
    if (expected == QDMI_JOB_STATUS_DONE ||
        expected == QDMI_JOB_STATUS_CANCELED ||
        expected == QDMI_JOB_STATUS_FAILED) {
      const auto count = runtime->requests.size();
      EXPECT_EQ(PCVL_QDMI_device_job_check(job, &actual), QDMI_SUCCESS);
      EXPECT_EQ(actual, expected);
      EXPECT_EQ(PCVL_QDMI_device_job_wait(job, 10), QDMI_SUCCESS);
      EXPECT_EQ(runtime->requests.size(), count);
    }
  }
}

TEST_F(PercevalDeviceTest, StatusAndResultPathsEncodeJobIds) {
  auto *job = submitted_job("id/one ?");
  runtime->push(200, R"({"status":"success"})");
  QDMI_Job_Status status = QDMI_JOB_STATUS_CREATED;
  ASSERT_EQ(PCVL_QDMI_device_job_check(job, &status), QDMI_SUCCESS);
  EXPECT_EQ(runtime->requests.back().url,
            "https://example.invalid/root/api/job/status/id%2Fone%20%3F");
  runtime->push(200, R"({"results":"serialized"})");
  EXPECT_EQ(results(job, QDMI_JOB_RESULT_CUSTOM2), "serialized");
  EXPECT_EQ(runtime->requests.back().url,
            "https://example.invalid/root/api/job/result/id%2Fone%20%3F");
}

TEST_F(PercevalDeviceTest, UnknownOrMalformedStatusDoesNotInventTransition) {
  auto *job = submitted_job();
  for (const std::string body :
       {R"({"status":"new-unknown-status"})", "{", "[]",
        R"({"nested":{"status":"success"}})", R"({"status":false})"}) {
    SCOPED_TRACE(body);
    runtime->push(200, body);
    QDMI_Job_Status status = QDMI_JOB_STATUS_CREATED;
    EXPECT_EQ(PCVL_QDMI_device_job_check(job, &status), QDMI_ERROR_FATAL);
  }
  runtime->push(200, R"({"status":"running"})");
  QDMI_Job_Status status = QDMI_JOB_STATUS_CREATED;
  EXPECT_EQ(PCVL_QDMI_device_job_check(job, &status), QDMI_SUCCESS);
  EXPECT_EQ(status, QDMI_JOB_STATUS_RUNNING);
}

TEST_F(PercevalDeviceTest, WaitUsesMonotonicBudgetForRequestsAndSleeps) {
  auto *job = submitted_job();
  runtime->repeated_reply = FakeRuntime::Reply{
      {pcvl::TransportError::None, 200, R"({"status":"running"})"}, 0ms};
  const auto start = runtime->now();
  EXPECT_EQ(PCVL_QDMI_device_job_wait(job, 1), QDMI_ERROR_TIMEOUT);
  EXPECT_EQ(runtime->now() - start, 1000ms);
  ASSERT_GT(runtime->requests.size(), 1U);
  for (size_t i = 1; i < runtime->requests.size(); ++i) {
    EXPECT_LE(runtime->requests[i].timeout, 1000ms);
  }
  for (const auto delay : runtime->sleeps) {
    EXPECT_LE(delay, 1000ms);
  }
}

TEST_F(PercevalDeviceTest, WaitDoesNotLetSlowHttpOutliveDeadline) {
  auto *job = submitted_job();
  runtime->push(200, R"({"status":"running"})", 1500ms);
  const auto start = runtime->now();
  EXPECT_EQ(PCVL_QDMI_device_job_wait(job, 1), QDMI_ERROR_TIMEOUT);
  EXPECT_EQ(runtime->now() - start, 1000ms);
  EXPECT_LE(runtime->requests.back().timeout, 1000ms);
  EXPECT_TRUE(runtime->sleeps.empty());
}

TEST_F(PercevalDeviceTest, WaitStopsWhenJobCompletes) {
  auto *job = submitted_job();
  runtime->push(200, R"({"status":"waiting"})");
  runtime->push(200, R"({"status":"running"})");
  runtime->push(200, R"({"status":"success"})");
  EXPECT_EQ(PCVL_QDMI_device_job_wait(job, 5), QDMI_SUCCESS);
  EXPECT_LT(runtime->now().time_since_epoch(), 5000ms);
  QDMI_Job_Status status = QDMI_JOB_STATUS_CREATED;
  EXPECT_EQ(PCVL_QDMI_device_job_check(job, &status), QDMI_SUCCESS);
  EXPECT_EQ(status, QDMI_JOB_STATUS_DONE);
}

TEST_F(PercevalDeviceTest, CancelRequiresConfirmationAndEncodesId) {
  auto *job = submitted_job("id/cancel");
  runtime->push(202, R"({"status":"cancel_requested"})");
  runtime->push(200, R"({"status":"cancel_requested"})");
  runtime->push(200, R"({"status":"canceled"})");
  EXPECT_EQ(PCVL_QDMI_device_job_cancel(job), QDMI_SUCCESS);
  ASSERT_GE(runtime->requests.size(), 4U);
  EXPECT_EQ(runtime->requests[1].method, "POST");
  EXPECT_EQ(runtime->requests[1].url,
            "https://example.invalid/root/api/job/cancel/id%2Fcancel");
  EXPECT_FALSE(runtime->sleeps.empty());
  const auto count = runtime->requests.size();
  QDMI_Job_Status status = QDMI_JOB_STATUS_CREATED;
  EXPECT_EQ(PCVL_QDMI_device_job_check(job, &status), QDMI_SUCCESS);
  EXPECT_EQ(status, QDMI_JOB_STATUS_CANCELED);
  EXPECT_EQ(PCVL_QDMI_device_job_cancel(job), QDMI_SUCCESS);
  EXPECT_EQ(runtime->requests.size(), count);
}

TEST_F(PercevalDeviceTest, CancelPendingTimesOutWithoutReportingCanceled) {
  auto *job = submitted_job();
  runtime->push(202, "{}");
  runtime->repeated_reply = FakeRuntime::Reply{
      {pcvl::TransportError::None, 200, R"({"status":"cancel_requested"})"},
      0ms};
  const auto start = runtime->now();
  EXPECT_EQ(PCVL_QDMI_device_job_cancel(job), QDMI_ERROR_TIMEOUT);
  EXPECT_EQ(runtime->now() - start, 10000ms);
  QDMI_Job_Status status = QDMI_JOB_STATUS_CREATED;
  EXPECT_EQ(PCVL_QDMI_device_job_check(job, &status), QDMI_SUCCESS);
  EXPECT_EQ(status, QDMI_JOB_STATUS_RUNNING);
}

TEST_F(PercevalDeviceTest, CancelDoesNotRewriteAlreadyCompletedJob) {
  auto *job = submitted_job();
  runtime->push(200, R"({"status":"success"})");
  QDMI_Job_Status status = QDMI_JOB_STATUS_CREATED;
  ASSERT_EQ(PCVL_QDMI_device_job_check(job, &status), QDMI_SUCCESS);
  const auto count = runtime->requests.size();
  EXPECT_EQ(PCVL_QDMI_device_job_cancel(job), QDMI_ERROR_INVALIDARGUMENT);
  EXPECT_EQ(runtime->requests.size(), count);
}

TEST_F(PercevalDeviceTest, CancellationObservesCompletionRaces) {
  for (const auto &[remote, expected] :
       std::vector<std::pair<std::string, int>>{
           {"success", QDMI_ERROR_INVALIDARGUMENT},
           {"error", QDMI_ERROR_FATAL}}) {
    auto *job = submitted_job();
    runtime->push(202, "{}");
    runtime->push(200, Json{{"status", remote}}.dump());
    EXPECT_EQ(PCVL_QDMI_device_job_cancel(job), expected);
  }
}

TEST_F(PercevalDeviceTest,
       ResultQueryRefreshesStatusAndCachesValidatedResponse) {
  auto *job = submitted_job();
  runtime->push(200, R"({"status":"success"})");
  runtime->push(
      200,
      R"({"results":"échantillons \"α\" \\ path","extra":{"results":"wrong"}})");
  const auto raw = Json::parse(results(job, QDMI_JOB_RESULT_CUSTOM1));
  EXPECT_EQ(raw["results"], "échantillons \"α\" \\ path");
  const auto count = runtime->requests.size();
  EXPECT_EQ(results(job, QDMI_JOB_RESULT_CUSTOM2),
            "échantillons \"α\" \\ path");
  EXPECT_EQ(runtime->requests.size(), count);
}

TEST_F(PercevalDeviceTest, UnsupportedResultsNeverFetchStatusOrData) {
  auto *job = submitted_job();
  const auto count = runtime->requests.size();
  for (const auto result :
       {QDMI_JOB_RESULT_STATEVECTOR_DENSE, QDMI_JOB_RESULT_CUSTOM3}) {
    EXPECT_EQ(
        PCVL_QDMI_device_job_get_results(job, 0, result, 0, nullptr, nullptr),
        QDMI_ERROR_NOTSUPPORTED);
  }
  EXPECT_EQ(runtime->requests.size(), count);
}

TEST_F(PercevalDeviceTest, ResultsRequireActualSuccessfulCompletion) {
  auto *job = submitted_job();
  runtime->push(200, R"({"status":"running"})");
  EXPECT_EQ(request_results(job, QDMI_JOB_RESULT_CUSTOM1),
            QDMI_ERROR_BADSTATE);
  runtime->push(200, R"({"status":"error"})");
  EXPECT_EQ(request_results(job, QDMI_JOB_RESULT_CUSTOM1),
            QDMI_ERROR_BADSTATE);
  const auto count = runtime->requests.size();
  EXPECT_EQ(request_results(job, QDMI_JOB_RESULT_CUSTOM1),
            QDMI_ERROR_BADSTATE);
  EXPECT_EQ(runtime->requests.size(), count);
}

TEST_F(PercevalDeviceTest, InvalidResultsAreNotCachedAndCanBeRetried) {
  auto *job = submitted_job();
  runtime->push(200, R"({"status":"success"})");
  runtime->push(200, "{");
  EXPECT_EQ(request_results(job, QDMI_JOB_RESULT_CUSTOM1), QDMI_ERROR_FATAL);
  runtime->push(200, R"({"results":"valid"})");
  EXPECT_EQ(results(job, QDMI_JOB_RESULT_CUSTOM2), "valid");
}

TEST_F(PercevalDeviceTest,
       SerializedResultsRequireTopLevelNonemptyStringWithoutNul) {
  for (const std::string body :
       {R"({})", R"({"results":[]})", R"({"results":""})",
        R"({"nested":{"results":"wrong"}})", R"({"results":"a\u0000b"})"}) {
    SCOPED_TRACE(body);
    auto *job = submitted_job();
    runtime->push(200, R"({"status":"success"})");
    runtime->push(200, body);
    EXPECT_EQ(request_results(job, QDMI_JOB_RESULT_CUSTOM2), QDMI_ERROR_FATAL);
  }
}

TEST_F(PercevalDeviceTest,
       StringBufferSizesIncludeNulAndShortBuffersStayUntouched) {
  size_t size = 0;
  ASSERT_EQ(PCVL_QDMI_device_session_query_device_property(
                session, QDMI_DEVICE_PROPERTY_NAME, 0, nullptr, &size),
            QDMI_SUCCESS);
  EXPECT_EQ(size, std::string("sim:ascella").size() + 1);
  std::vector<char> small(size - 1, '#');
  EXPECT_EQ(PCVL_QDMI_device_session_query_device_property(
                session, QDMI_DEVICE_PROPERTY_NAME, small.size(), small.data(),
                &size),
            QDMI_ERROR_INVALIDARGUMENT);
  EXPECT_TRUE(
      std::all_of(small.begin(), small.end(), [](char c) { return c == '#'; }));
  std::vector<char> exact(size, '#');
  EXPECT_EQ(PCVL_QDMI_device_session_query_device_property(
                session, QDMI_DEVICE_PROPERTY_NAME, exact.size(), exact.data(),
                &size),
            QDMI_SUCCESS);
  EXPECT_EQ(exact.back(), '\0');
  EXPECT_EQ(std::string(exact.data()), "sim:ascella");
  EXPECT_TRUE(runtime->requests.empty());
}

TEST_F(PercevalDeviceTest, AdvertisedProgramFormatsAndVersionsAreLocal) {
  EXPECT_FALSE(device_property(session, QDMI_DEVICE_PROPERTY_VERSION).empty());
  EXPECT_FALSE(
      device_property(session, QDMI_DEVICE_PROPERTY_LIBRARYVERSION).empty());
  size_t size = 0;
  ASSERT_EQ(PCVL_QDMI_device_session_query_device_property(
                session, QDMI_DEVICE_PROPERTY_SUPPORTEDPROGRAMFORMATS, 0,
                nullptr, &size),
            QDMI_SUCCESS);
  ASSERT_EQ(size, sizeof(QDMI_Program_Format));
  QDMI_Program_Format format = QDMI_PROGRAM_FORMAT_QASM2;
  EXPECT_EQ(PCVL_QDMI_device_session_query_device_property(
                session, QDMI_DEVICE_PROPERTY_SUPPORTEDPROGRAMFORMATS,
                sizeof(format) - 1, &format, nullptr),
            QDMI_ERROR_INVALIDARGUMENT);
  EXPECT_EQ(PCVL_QDMI_device_session_query_device_property(
                session, QDMI_DEVICE_PROPERTY_SUPPORTEDPROGRAMFORMATS,
                sizeof(format), &format, nullptr),
            QDMI_SUCCESS);
  EXPECT_EQ(format, QDMI_PROGRAM_FORMAT_CUSTOM1);
  EXPECT_TRUE(runtime->requests.empty());
}

TEST_F(PercevalDeviceTest, MetadataUsesScopedFieldsAndCachesCustomProperties) {
  runtime->push(200, PLATFORM);
  const auto specs =
      Json::parse(device_property(session, QDMI_DEVICE_PROPERTY_CUSTOM1));
  EXPECT_EQ(specs["architecture"]["modes"], 6);
  EXPECT_EQ(Json::parse(device_property(
                session, QDMI_DEVICE_PROPERTY_CUSTOM2))["fidelity"],
            0.98);
  EXPECT_EQ(Json::parse(device_property(session, QDMI_DEVICE_PROPERTY_CUSTOM3)),
            Json::parse(PLATFORM));
  EXPECT_EQ(Json::parse(
                device_property(session, QDMI_DEVICE_PROPERTY_CUSTOM4))["name"],
            "chip");
  EXPECT_EQ(Json::parse(device_property(session,
                                        QDMI_DEVICE_PROPERTY_CUSTOM5))["modes"],
            6);
  ASSERT_EQ(runtime->requests.size(), 1U);
  EXPECT_EQ(
      runtime->requests[0].url,
      "https://example.invalid/root/api/platforms/sim%3Aascella/processor");
}

TEST_F(PercevalDeviceTest, MissingMetadataFieldsAreNotSupported) {
  runtime->push(
      200,
      R"({"status":"available","specs":{},"nested":{"perfs":{"wrong":true}}})");
  for (const auto prop :
       {QDMI_DEVICE_PROPERTY_CUSTOM2, QDMI_DEVICE_PROPERTY_CUSTOM4,
        QDMI_DEVICE_PROPERTY_CUSTOM5}) {
    EXPECT_EQ(request_device_property(session, prop), QDMI_ERROR_NOTSUPPORTED);
  }
  EXPECT_EQ(runtime->requests.size(), 1U);
}

TEST_F(PercevalDeviceTest, MetadataParsingDoesNotCacheMalformedJson) {
  runtime->push(200, "{");
  EXPECT_EQ(request_device_property(session, QDMI_DEVICE_PROPERTY_CUSTOM1),
            QDMI_ERROR_FATAL);
  runtime->push(200, PLATFORM);
  EXPECT_FALSE(device_property(session, QDMI_DEVICE_PROPERTY_CUSTOM1).empty());
}

TEST_F(PercevalDeviceTest,
       DeviceStatusAlwaysRefreshesAndStaysIsolatedPerSession) {
  auto *other = new_session("sim:other", "other-token");
  ASSERT_EQ(PCVL_QDMI_device_session_init(other), QDMI_SUCCESS);
  QDMI_Device_Status actual = QDMI_DEVICE_STATUS_OFFLINE;
  runtime->push(200, R"({"status":"busy","specs":{}})");
  EXPECT_EQ(PCVL_QDMI_device_session_query_device_property(
                session, QDMI_DEVICE_PROPERTY_STATUS, sizeof(actual), &actual,
                nullptr),
            QDMI_SUCCESS);
  EXPECT_EQ(actual, QDMI_DEVICE_STATUS_BUSY);
  runtime->push(200, R"({"status":"maintenance","specs":{}})");
  EXPECT_EQ(
      PCVL_QDMI_device_session_query_device_property(
          other, QDMI_DEVICE_PROPERTY_STATUS, sizeof(actual), &actual, nullptr),
      QDMI_SUCCESS);
  EXPECT_EQ(actual, QDMI_DEVICE_STATUS_MAINTENANCE);
  EXPECT_EQ(runtime->requests.back().token, "other-token");
  runtime->push(200, R"({"status":"available","specs":{}})");
  EXPECT_EQ(PCVL_QDMI_device_session_query_device_property(
                session, QDMI_DEVICE_PROPERTY_STATUS, sizeof(actual), &actual,
                nullptr),
            QDMI_SUCCESS);
  EXPECT_EQ(actual, QDMI_DEVICE_STATUS_IDLE);
  EXPECT_EQ(runtime->requests.size(), 3U);
}

TEST_F(PercevalDeviceTest,
       StatusAfterMetadataStillRefreshesAndUnknownStatusFails) {
  runtime->push(200, PLATFORM);
  EXPECT_FALSE(device_property(session, QDMI_DEVICE_PROPERTY_CUSTOM1).empty());
  runtime->push(200, R"({"status":"offline","specs":{}})");
  QDMI_Device_Status actual = QDMI_DEVICE_STATUS_IDLE;
  EXPECT_EQ(PCVL_QDMI_device_session_query_device_property(
                session, QDMI_DEVICE_PROPERTY_STATUS, sizeof(actual), &actual,
                nullptr),
            QDMI_SUCCESS);
  EXPECT_EQ(actual, QDMI_DEVICE_STATUS_OFFLINE);
  runtime->push(200, R"({"status":"unknown","specs":{}})");
  EXPECT_EQ(PCVL_QDMI_device_session_query_device_property(
                session, QDMI_DEVICE_PROPERTY_STATUS, sizeof(actual), &actual,
                nullptr),
            QDMI_ERROR_FATAL);
}

TEST_F(PercevalDeviceTest, MetadataMapsAuthenticationAndServerFailures) {
  for (const long code : {401L, 403L, 429L, 500L}) {
    auto *s = new_session();
    ASSERT_EQ(PCVL_QDMI_device_session_init(s), QDMI_SUCCESS);
    runtime->push(code, "{}");
    EXPECT_EQ(request_device_property(s, QDMI_DEVICE_PROPERTY_CUSTOM1),
              code == 401 || code == 403 ? QDMI_ERROR_PERMISSIONDENIED
                                         : QDMI_ERROR_FATAL);
  }
}

TEST_F(PercevalDeviceTest, UnsupportedTopologyAndOperationsStayExplicit) {
  runtime->push(
      200,
      R"({"specs":{"constraints":{"max_mode_count":20},"available_commands":["probs"]}})");
  for (const auto prop :
       {QDMI_DEVICE_PROPERTY_QUBITSNUM, QDMI_DEVICE_PROPERTY_SITES,
        QDMI_DEVICE_PROPERTY_OPERATIONS, QDMI_DEVICE_PROPERTY_COUPLINGMAP}) {
    EXPECT_EQ(request_device_property(session, prop), QDMI_ERROR_NOTSUPPORTED);
  }
  EXPECT_EQ(
      PCVL_QDMI_device_session_query_site_property(
          session, nullptr, QDMI_SITE_PROPERTY_INDEX, 0, nullptr, nullptr),
      QDMI_ERROR_INVALIDARGUMENT);
  EXPECT_EQ(PCVL_QDMI_device_session_query_operation_property(
                session, nullptr, 0, nullptr, 0, nullptr,
                QDMI_OPERATION_PROPERTY_NAME, 0, nullptr, nullptr),
            QDMI_ERROR_INVALIDARGUMENT);
  EXPECT_EQ(runtime->requests.size(), 1U);
}

TEST_F(PercevalDeviceTest, ProbesForRemotePropertiesAndResultsNeverUseHttp) {
  for (const auto prop :
       {QDMI_DEVICE_PROPERTY_STATUS, QDMI_DEVICE_PROPERTY_CUSTOM1,
        QDMI_DEVICE_PROPERTY_CUSTOM2, QDMI_DEVICE_PROPERTY_CUSTOM3,
        QDMI_DEVICE_PROPERTY_CUSTOM4, QDMI_DEVICE_PROPERTY_CUSTOM5}) {
    EXPECT_EQ(PCVL_QDMI_device_session_query_device_property(session, prop, 0,
                                                             nullptr, nullptr),
              QDMI_SUCCESS);
  }
  auto *job = new_job();
  for (const auto result : {QDMI_JOB_RESULT_CUSTOM1, QDMI_JOB_RESULT_CUSTOM2}) {
    EXPECT_EQ(
        PCVL_QDMI_device_job_get_results(job, 0, result, 0, nullptr, nullptr),
        QDMI_ERROR_OUTOFRANGE);
  }
  ASSERT_EQ(set_program(job), QDMI_SUCCESS);
  for (const auto result : {QDMI_JOB_RESULT_CUSTOM1, QDMI_JOB_RESULT_CUSTOM2}) {
    EXPECT_EQ(
        PCVL_QDMI_device_job_get_results(job, 0, result, 0, nullptr, nullptr),
        QDMI_ERROR_BADSTATE);
  }
  for (const auto prop :
       {QDMI_DEVICE_JOB_PROPERTY_ID, QDMI_DEVICE_JOB_PROPERTY_PROGRAMFORMAT,
        QDMI_DEVICE_JOB_PROPERTY_SHOTSNUM}) {
    EXPECT_EQ(
        PCVL_QDMI_device_job_query_property(job, prop, 0, nullptr, nullptr),
        QDMI_SUCCESS);
  }
  EXPECT_TRUE(runtime->requests.empty());
}

TEST_F(PercevalDeviceTest, ClientHttpErrorsMapToArgumentAndStateErrors) {
  for (const auto &[code, expected] :
       std::vector<std::pair<long, int>>{{400, QDMI_ERROR_INVALIDARGUMENT},
                                         {404, QDMI_ERROR_INVALIDARGUMENT},
                                         {409, QDMI_ERROR_BADSTATE},
                                         {422, QDMI_ERROR_INVALIDARGUMENT}}) {
    auto *job = new_job();
    ASSERT_EQ(set_program(job), QDMI_SUCCESS);
    runtime->push(code, "{}");
    EXPECT_EQ(PCVL_QDMI_device_job_submit(job), expected);
  }
}

TEST_F(PercevalDeviceTest, MetadataFallsBackOnlyWhenEndpointIsMissing) {
  for (const long code : {404L, 405L}) {
    auto *s = new_session("sim:legacy");
    ASSERT_EQ(PCVL_QDMI_device_session_init(s), QDMI_SUCCESS);
    runtime->push(code, "{}");
    runtime->push(200, PLATFORM);
    EXPECT_FALSE(device_property(s, QDMI_DEVICE_PROPERTY_CUSTOM1).empty());
    EXPECT_EQ(runtime->requests.back().url,
              "https://example.invalid/root/api/platform/sim%3Alegacy");
  }
  EXPECT_EQ(runtime->requests.size(), 4U);
}

TEST_F(PercevalDeviceTest, ASessionCapturesItsRuntimeAtAllocation) {
  const auto replacement = std::make_shared<FakeRuntime>();
  pcvl::set_runtime_for_testing(replacement);
  runtime->push(200, PLATFORM);
  EXPECT_FALSE(device_property(session, QDMI_DEVICE_PROPERTY_CUSTOM1).empty());
  EXPECT_EQ(runtime->requests.size(), 1U);
  EXPECT_TRUE(replacement->requests.empty());
  auto *other = new_session();
  ASSERT_EQ(PCVL_QDMI_device_session_init(other), QDMI_SUCCESS);
  replacement->push(200, PLATFORM);
  EXPECT_FALSE(device_property(other, QDMI_DEVICE_PROPERTY_CUSTOM1).empty());
  EXPECT_EQ(replacement->requests.size(), 1U);
  EXPECT_TRUE(replacement->replies.empty());
  pcvl::set_runtime_for_testing(runtime);
}

TEST_F(PercevalDeviceTest,
       ADeviceMustBeInitializedBeforeSessionInitialization) {
  auto *s = new_session();
  ASSERT_EQ(PCVL_QDMI_device_finalize(), QDMI_SUCCESS);
  EXPECT_EQ(PCVL_QDMI_device_session_init(s), QDMI_ERROR_BADSTATE);
  ASSERT_EQ(PCVL_QDMI_device_initialize(), QDMI_SUCCESS);
  EXPECT_EQ(PCVL_QDMI_device_session_init(s), QDMI_SUCCESS);
  EXPECT_TRUE(runtime->requests.empty());
}

TEST_F(PercevalDeviceTest,
       ProgramReadbackReturnsCopiedInputAndRejectsShortBuffer) {
  auto *job = new_job();
  std::string input = PROGRAM;
  ASSERT_EQ(set_program(job, input), QDMI_SUCCESS);
  input.front() = '?';
  size_t size = 0;
  ASSERT_EQ(PCVL_QDMI_device_job_get_program(job, 0, 0, nullptr, &size),
            QDMI_SUCCESS);
  EXPECT_EQ(size, PROGRAM.size() + 1);
  std::vector<char> value(size + 1, '!');
  EXPECT_EQ(
      PCVL_QDMI_device_job_get_program(job, 0, size - 1, value.data(), nullptr),
      QDMI_ERROR_INVALIDARGUMENT);
  EXPECT_TRUE(
      std::all_of(value.begin(), value.end(), [](char c) { return c == '!'; }));
  EXPECT_EQ(
      PCVL_QDMI_device_job_get_program(job, 0, size, value.data(), nullptr),
      QDMI_SUCCESS);
  EXPECT_EQ(std::string(value.data(), size - 1), PROGRAM);
  EXPECT_EQ(value[size - 1], '\0');
  EXPECT_EQ(value.back(), '!');
}

TEST_F(PercevalDeviceTest, ResultsUseExactNulTerminatedBufferContract) {
  auto *job = submitted_job();
  runtime->push(200, R"({"status":"success"})");
  runtime->push(200, R"({"results":"éα"})");
  size_t size = 0;
  ASSERT_EQ(PCVL_QDMI_device_job_get_results(job, 0, QDMI_JOB_RESULT_CUSTOM2, 0,
                                             nullptr, &size),
            QDMI_SUCCESS);
  EXPECT_EQ(size, std::string("éα").size() + 1);
  const auto requests = runtime->requests.size();
  std::vector<char> value(size, '!');
  EXPECT_EQ(PCVL_QDMI_device_job_get_results(job, 0, QDMI_JOB_RESULT_CUSTOM2,
                                             size - 1, value.data(), nullptr),
            QDMI_ERROR_INVALIDARGUMENT);
  EXPECT_TRUE(
      std::all_of(value.begin(), value.end(), [](char c) { return c == '!'; }));
  EXPECT_EQ(PCVL_QDMI_device_job_get_results(job, 0, QDMI_JOB_RESULT_CUSTOM2, size,
                                             value.data(), nullptr),
            QDMI_SUCCESS);
  EXPECT_EQ(std::string(value.data()), "éα");
  EXPECT_EQ(value.back(), '\0');
  EXPECT_EQ(runtime->requests.size(), requests);
}

TEST_F(PercevalDeviceTest, RawResultsMayBeAnyJsonObjectButNotAnArray) {
  auto *job = submitted_job();
  runtime->push(200, R"({"status":"success"})");
  runtime->push(200, "[]");
  EXPECT_EQ(request_results(job, QDMI_JOB_RESULT_CUSTOM1), QDMI_ERROR_FATAL);
  runtime->push(200, R"({"other":{"results":"nested"}})");
  EXPECT_EQ(Json::parse(results(job, QDMI_JOB_RESULT_CUSTOM1)),
            Json::parse(R"({"other":{"results":"nested"}})"));
  runtime->push(200, R"({"results":"now-ready"})");
  EXPECT_EQ(results(job, QDMI_JOB_RESULT_CUSTOM2), "now-ready");
}

TEST_F(PercevalDeviceTest, ResultFailuresRemainRetryable) {
  auto *job = submitted_job();
  runtime->push(200, R"({"status":"success"})");
  runtime->push(403, "{}");
  EXPECT_EQ(request_results(job, QDMI_JOB_RESULT_CUSTOM2),
            QDMI_ERROR_PERMISSIONDENIED);
  runtime->transport_error(pcvl::TransportError::Timeout);
  EXPECT_EQ(request_results(job, QDMI_JOB_RESULT_CUSTOM2), QDMI_ERROR_TIMEOUT);
  runtime->push(200, R"({"results":"ok"})");
  EXPECT_EQ(results(job, QDMI_JOB_RESULT_CUSTOM2), "ok");
}

TEST_F(PercevalDeviceTest, CancellationDoesNotTurnRejectedRequestsIntoSuccess) {
  for (const long code : {401L, 403L, 500L}) {
    auto *job = submitted_job();
    runtime->push(code, "{}");
    EXPECT_EQ(PCVL_QDMI_device_job_cancel(job),
              code == 500 ? QDMI_ERROR_FATAL : QDMI_ERROR_PERMISSIONDENIED);
  }
  auto *job = submitted_job();
  runtime->push(202, "{}", 11000ms);
  const auto start = runtime->now();
  EXPECT_EQ(PCVL_QDMI_device_job_cancel(job), QDMI_ERROR_TIMEOUT);
  EXPECT_EQ(runtime->now() - start, 10000ms);
  EXPECT_EQ(runtime->requests.back().timeout, 10000ms);
}

TEST_F(PercevalDeviceTest, WaitWithoutDeadlineStillStopsAtTerminalStatus) {
  auto *job = submitted_job();
  runtime->push(200, R"({"status":"waiting"})");
  runtime->push(200, R"({"status":"success"})");
  EXPECT_EQ(PCVL_QDMI_device_job_wait(job, 0), QDMI_SUCCESS);
  EXPECT_LT(runtime->now().time_since_epoch(), 10000ms);
}

TEST_F(PercevalDeviceTest, JsonCannotHideTrailingDataBehindRawNul) {
  auto *job = new_job();
  std::string malformed_program = PROGRAM;
  malformed_program.push_back('\0');
  malformed_program += "ignored trailing bytes";
  EXPECT_EQ(set_program(job, malformed_program), QDMI_ERROR_INVALIDARGUMENT);
  ASSERT_EQ(set_program(job), QDMI_SUCCESS);
  std::string malformed_response = R"({"job_id":"ok"})";
  malformed_response.push_back('\0');
  malformed_response += "ignored trailing bytes";
  runtime->push(200, malformed_response);
  EXPECT_EQ(PCVL_QDMI_device_job_submit(job), QDMI_ERROR_FATAL);
}

TEST_F(PercevalDeviceTest,
       SiteAndOperationValidationPrecedesUnsupportedResponse) {
  // Opaque handles are never dereferenced for unsupported photonic topology.
  std::byte storage{};
  auto *site = reinterpret_cast<PCVL_QDMI_Site>(&storage);
  auto *operation = reinterpret_cast<PCVL_QDMI_Operation>(&storage);
  EXPECT_EQ(PCVL_QDMI_device_session_query_site_property(
                session, site, QDMI_SITE_PROPERTY_INDEX, 0, nullptr, nullptr),
            QDMI_ERROR_INVALIDARGUMENT);
  EXPECT_EQ(PCVL_QDMI_device_session_query_site_property(
                session, site, QDMI_SITE_PROPERTY_MAX, 0, nullptr, nullptr),
            QDMI_ERROR_INVALIDARGUMENT);
  char value = '!';
  EXPECT_EQ(PCVL_QDMI_device_session_query_site_property(
                session, site, QDMI_SITE_PROPERTY_INDEX, 0, &value, nullptr),
            QDMI_ERROR_INVALIDARGUMENT);
  EXPECT_EQ(PCVL_QDMI_device_session_query_operation_property(
                session, operation, 0, nullptr, 0, nullptr,
                QDMI_OPERATION_PROPERTY_NAME, 0, nullptr, nullptr),
            QDMI_ERROR_INVALIDARGUMENT);
  EXPECT_EQ(PCVL_QDMI_device_session_query_operation_property(
                session, operation, 1, nullptr, 0, nullptr,
                QDMI_OPERATION_PROPERTY_NAME, 0, nullptr, nullptr),
            QDMI_ERROR_INVALIDARGUMENT);
  EXPECT_EQ(PCVL_QDMI_device_session_query_operation_property(
                session, operation, 0, nullptr, 1, nullptr,
                QDMI_OPERATION_PROPERTY_NAME, 0, nullptr, nullptr),
            QDMI_ERROR_INVALIDARGUMENT);
  EXPECT_EQ(PCVL_QDMI_device_session_query_operation_property(
                session, operation, 0, nullptr, 0, nullptr,
                QDMI_OPERATION_PROPERTY_MAX, 0, nullptr, nullptr),
            QDMI_ERROR_INVALIDARGUMENT);
  EXPECT_TRUE(runtime->requests.empty());
}

TEST_F(PercevalDeviceTest, DotSegmentsCannotChangeTheRequestedResource) {
  for (const auto &id : {std::string("."), std::string("..")}) {
    const auto encoded = id == "." ? "%2E" : "%2E%2E";
    auto *job = submitted_job(id);
    runtime->push(200, R"({"status":"running"})");
    QDMI_Job_Status status = QDMI_JOB_STATUS_CREATED;
    EXPECT_EQ(PCVL_QDMI_device_job_check(job, &status), QDMI_SUCCESS);
    EXPECT_EQ(runtime->requests.back().url,
              std::string("https://example.invalid/root/api/job/status/") +
                  encoded);
    auto *s = new_session(id);
    ASSERT_EQ(PCVL_QDMI_device_session_init(s), QDMI_SUCCESS);
    runtime->push(200, PLATFORM);
    EXPECT_FALSE(device_property(s, QDMI_DEVICE_PROPERTY_CUSTOM1).empty());
    EXPECT_EQ(runtime->requests.back().url,
              std::string("https://example.invalid/root/api/platforms/") +
                  encoded + "/processor");
  }
}

TEST_F(PercevalDeviceTest, RuntimeExceptionsCannotEscapeTheCAbi) {
  auto *job = submitted_job();
  QDMI_Job_Status status = QDMI_JOB_STATUS_CREATED;
  runtime->fail_allocation = true;
  EXPECT_EQ(PCVL_QDMI_device_job_check(job, &status), QDMI_ERROR_OUTOFMEM);
  runtime->fail_unexpectedly = true;
  EXPECT_EQ(PCVL_QDMI_device_job_check(job, &status), QDMI_ERROR_FATAL);
  runtime->push(200, R"({"status":"running"})");
  EXPECT_EQ(PCVL_QDMI_device_job_check(job, &status), QDMI_SUCCESS);
  EXPECT_EQ(status, QDMI_JOB_STATUS_RUNNING);
}

TEST_F(PercevalDeviceTest, ShotCountsMustFitSizeTWithoutRounding) {
  auto *job = new_job();
  auto program = Json::parse(PROGRAM);
  program["payload"]["max_shots"] = std::numeric_limits<size_t>::max();
  ASSERT_EQ(set_program(job, program.dump()), QDMI_SUCCESS);
  size_t shots = 0;
  EXPECT_EQ(PCVL_QDMI_device_job_query_property(
                job, QDMI_DEVICE_JOB_PROPERTY_SHOTSNUM, sizeof(shots), &shots,
                nullptr),
            QDMI_SUCCESS);
  EXPECT_EQ(shots, std::numeric_limits<size_t>::max());
  EXPECT_EQ(
      set_program(
          job,
          R"({"pcvl_version":"1","payload":{"command":"sample_count","max_shots":18446744073709551616}})"),
      QDMI_ERROR_INVALIDARGUMENT);
}

TEST_F(PercevalDeviceTest,
       MaximumWaitTimeoutDoesNotOverflowWithNegativeClockEpoch) {
  auto *job = submitted_job();
  runtime->time = pcvl::Clock::time_point{} - 1000ms;
  runtime->push(200, R"({"status":"success"})");
  EXPECT_EQ(PCVL_QDMI_device_job_wait(job, std::numeric_limits<size_t>::max()),
            QDMI_SUCCESS);
  EXPECT_EQ(runtime->requests.back().timeout, 10000ms);
}

TEST_F(PercevalDeviceTest, DeadlineSaturatesAtMaximumClockTimePoint) {
  auto *job = submitted_job();
  runtime->time = pcvl::Clock::time_point::max() - 5ms;
  runtime->push(200, R"({"status":"running"})", 10ms);
  EXPECT_EQ(PCVL_QDMI_device_job_wait(job, 1), QDMI_ERROR_TIMEOUT);
  EXPECT_EQ(runtime->now(), pcvl::Clock::time_point::max());
  EXPECT_EQ(runtime->requests.back().timeout, 5ms);
  EXPECT_TRUE(runtime->sleeps.empty());
}

TEST_F(PercevalDeviceTest, DeviceConformance) {
  runtime->repeated_reply = FakeRuntime::Reply{
      {pcvl::TransportError::None, 200,
       R"({
         "status":"available",
         "specs":{"qdmi":{
           "version":1,"encoding":"dual_rail","mode_count":4,
           "qubits":[{"index":7,"modes":[0,1]},{"index":12,"modes":[2,3]}],
           "operations":[{"name":"cz","qubits_num":2,"parameters_num":0,
                          "sites":[[7,12]],"fidelity":0.95,"duration":100}],
           "duration_unit":"ns"
         }}
       })"}};
  qdmi::conformance::check_device(
      session, QDMI_PROGRAM_FORMAT_CUSTOM1,
      std::span{PROGRAM.c_str(), PROGRAM.size() + 1});
  ASSERT_FALSE(runtime->requests.empty());
  for (const auto &request : runtime->requests) {
    EXPECT_EQ(request.method, "GET");
    EXPECT_EQ(request.url,
              "https://example.invalid/root/api/platforms/sim%3Aascella/processor");
  }
}

} // namespace

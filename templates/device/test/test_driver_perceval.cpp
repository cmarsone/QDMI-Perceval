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

#include "driver_test_device.hpp"
#include "qdmi/client.h"
#include "qdmi_example_driver.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <dlfcn.h>
#include <filesystem>
#include <fstream>
#include <functional>
#include <gtest/gtest.h>
#include <iomanip>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {
using Json = nlohmann::json;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

class DriverRuntime final : public pcvl::Runtime {
public:
  std::deque<pcvl::HttpResponse> responses;
  std::vector<pcvl::HttpRequest> requests;
  pcvl::Clock::time_point time{};
  bool keep_running = false;
  void push(long code, const std::string &body) {
    responses.push_back({pcvl::TransportError::None, code, body});
  }
  pcvl::HttpResponse request(const pcvl::HttpRequest &req) override {
    requests.push_back(req);
    if (!responses.empty()) {
      auto response = std::move(responses.front());
      responses.pop_front();
      return response;
    }
    if (keep_running) {
      return {pcvl::TransportError::None, 200, R"({"status":"running"})"};
    }
    ADD_FAILURE() << "Unexpected HTTP request through driver: " << req.method
                  << " " << req.url;
    return {pcvl::TransportError::Failure, 0, {}};
  }
  pcvl::Clock::time_point now() const override { return time; }
  void sleep_for(std::chrono::milliseconds duration) override {
    time += duration;
  }
};

Json driver_profile() {
  return Json::parse(R"({"version":1,"encoding":"dual_rail","mode_count":4,
      "qubits":[{"index":7,"modes":[0,1]},{"index":12,"modes":[2,3]}],
      "operations":[{"name":"rz","qubits_num":1,"parameters_num":1,"sites":[[7],[12]],"fidelity":0.99}]})");
}

class PercevalDriverTest : public ::testing::Test {
protected:
  struct LoadedDevice {
    void *handle = nullptr;
    void (*set_runtime)(pcvl::Runtime *) = nullptr;
    size_t (*references)() = nullptr;
    int (*initialize)() = nullptr;
    int (*finalize)() = nullptr;
  };
  DriverRuntime runtime;
  std::vector<LoadedDevice> loaded;
  std::vector<QDMI_Session> sessions;
  std::vector<QDMI_Job> jobs;
  fs::path directory;
  fs::path config;
  std::optional<std::string> previous_conf;

  template <class F> static F symbol(void *handle, const char *name) {
    return reinterpret_cast<F>(dlsym(handle, name));
  }
  size_t load_hook(const fs::path &path) {
    LoadedDevice device;
    device.handle = dlopen(path.string().c_str(), RTLD_NOW | RTLD_LOCAL);
    EXPECT_NE(device.handle, nullptr);
    if (device.handle == nullptr) {
      return loaded.size();
    }
    device.set_runtime = symbol<decltype(device.set_runtime)>(
        device.handle, "PCVL_QDMI_test_set_runtime");
    device.references = symbol<decltype(device.references)>(
        device.handle, "PCVL_QDMI_test_runtime_references");
    device.initialize = symbol<decltype(device.initialize)>(
        device.handle, "PCVL_QDMI_device_initialize");
    device.finalize = symbol<decltype(device.finalize)>(
        device.handle, "PCVL_QDMI_device_finalize");
    EXPECT_NE(device.set_runtime, nullptr);
    EXPECT_NE(device.references, nullptr);
    EXPECT_NE(device.initialize, nullptr);
    EXPECT_NE(device.finalize, nullptr);
    if (device.set_runtime != nullptr) {
      device.set_runtime(&runtime);
    }
    loaded.push_back(device);
    return loaded.size() - 1;
  }
  void SetUp() override {
    if (const auto *value = std::getenv("QDMI_CONF")) {
      previous_conf = value;
    }
    const auto *info = ::testing::UnitTest::GetInstance()->current_test_info();
    directory =
        fs::current_path() / (std::string("driver-perceval-") + info->name());
    ASSERT_TRUE(fs::create_directories(directory) ||
                fs::is_directory(directory));
    config = directory / "qdmi.conf";
    ASSERT_EQ(setenv("QDMI_CONF", config.string().c_str(), 1), 0);
    load_hook(PCVL_TEST_DEVICE_PATH);
    ASSERT_EQ(loaded.size(), 1U);
    ASSERT_NE(loaded[0].set_runtime, nullptr);
    ASSERT_NE(loaded[0].references, nullptr);
    EXPECT_EQ(loaded[0].references(), 1U);
  }
  void release_sessions() {
    for (auto *job : jobs) {
      QDMI_job_free(job);
    }
    jobs.clear();
    for (auto *session : sessions) {
      QDMI_session_free(session);
    }
    sessions.clear();
  }
  void TearDown() override {
    release_sessions();
    EXPECT_EQ(QDMI_driver_shutdown(), QDMI_SUCCESS);
    EXPECT_TRUE(runtime.responses.empty());
    for (auto &device : loaded) {
      if (device.references != nullptr) {
        EXPECT_EQ(device.references(), 1U);
      }
      if (device.set_runtime != nullptr) {
        device.set_runtime(nullptr);
      }
      if (device.handle != nullptr) {
        EXPECT_EQ(dlclose(device.handle), 0);
      }
    }
    loaded.clear();
    if (previous_conf) {
      EXPECT_EQ(setenv("QDMI_CONF", previous_conf->c_str(), 1), 0);
    } else {
      EXPECT_EQ(unsetenv("QDMI_CONF"), 0);
    }
    std::error_code ignored;
    fs::remove_all(directory, ignored);
  }
  static std::string quote(const std::string &value) {
    std::ostringstream s;
    s << std::quoted(value);
    return s.str();
  }
  static void write_file(const fs::path &path, const std::string &value) {
    std::ofstream stream(path);
    ASSERT_TRUE(stream.is_open());
    stream << value;
    stream.close();
    ASSERT_TRUE(stream.good());
  }
  void write_config(const std::string &value) { write_file(config, value); }
  static std::string
  entry(const fs::path &library = fs::path(PCVL_TEST_DEVICE_PATH),
        const std::string &suffix = "") {
    return quote(library.string()) + " PCVL" + suffix + "\n";
  }
  void init_default_config() {
    write_config(entry(fs::path(PCVL_TEST_DEVICE_PATH),
                       " " + quote("https://configured.invalid") + " " +
                           quote("sim:configured")));
    ASSERT_EQ(QDMI_driver_init(), QDMI_SUCCESS);
  }
  QDMI_Session allocate() {
    QDMI_Session session = nullptr;
    EXPECT_EQ(QDMI_session_alloc(&session), QDMI_SUCCESS);
    if (session != nullptr) {
      sessions.push_back(session);
    }
    return session;
  }
  static int set(QDMI_Session session, QDMI_Session_Parameter parameter,
                 const std::string &value) {
    return QDMI_session_set_parameter(session, parameter, value.size(),
                                      value.data());
  }
  QDMI_Session configured_client(bool mapping = true) {
    auto *session = allocate();
    EXPECT_EQ(set(session, QDMI_SESSION_PARAMETER_TOKEN, "fixture-token"),
              QDMI_SUCCESS);
    if (mapping) {
      EXPECT_EQ(
          set(session, QDMI_SESSION_PARAMETER_CUSTOM3, driver_profile().dump()),
          QDMI_SUCCESS);
    }
    EXPECT_EQ(QDMI_session_init(session), QDMI_SUCCESS);
    return session;
  }
  static std::vector<QDMI_Device> devices(QDMI_Session session) {
    size_t bytes = 0;
    const auto rc = QDMI_session_query_session_property(
        session, QDMI_SESSION_PROPERTY_DEVICES, 0, nullptr, &bytes);
    EXPECT_EQ(rc, QDMI_SUCCESS);
    if (rc != QDMI_SUCCESS) {
      return {};
    }
    std::vector<QDMI_Device> values(bytes / sizeof(QDMI_Device));
    if (!values.empty()) {
      EXPECT_EQ(QDMI_session_query_session_property(
                    session, QDMI_SESSION_PROPERTY_DEVICES, bytes,
                    values.data(), nullptr),
                QDMI_SUCCESS);
    }
    return values;
  }
  static QDMI_Device single_device(QDMI_Session session) {
    const auto values = devices(session);
    EXPECT_EQ(values.size(), 1U);
    return values.empty() ? nullptr : values[0];
  }
  using Reader = std::function<int(size_t, void *, size_t *)>;
  static Reader device_read(QDMI_Device device, QDMI_Device_Property property) {
    return [=](size_t n, void *out, size_t *required) {
      return QDMI_device_query_device_property(device, property, n, out,
                                               required);
    };
  }
  static Reader result_read(QDMI_Job job, QDMI_Job_Result result) {
    return [=](size_t n, void *out, size_t *required) {
      return QDMI_job_get_results(job, 0, result, n, out, required);
    };
  }
  static std::string text(const Reader &read) {
    size_t n = 0;
    const auto rc = read(0, nullptr, &n);
    EXPECT_EQ(rc, QDMI_SUCCESS);
    if (rc != QDMI_SUCCESS || n == 0) {
      return {};
    }
    std::vector<char> out(n, '!');
    EXPECT_EQ(read(n, out.data(), nullptr), QDMI_SUCCESS);
    EXPECT_EQ(out.back(), '\0');
    return {out.data(), n - 1};
  }
  template <class T> static std::vector<T> array(const Reader &read) {
    size_t n = 0;
    const auto rc = read(0, nullptr, &n);
    EXPECT_EQ(rc, QDMI_SUCCESS);
    if (rc != QDMI_SUCCESS) {
      return {};
    }
    EXPECT_EQ(n % sizeof(T), 0U);
    std::vector<T> out(n / sizeof(T));
    if (!out.empty()) {
      EXPECT_EQ(read(n, out.data(), nullptr), QDMI_SUCCESS);
    }
    return out;
  }
  QDMI_Job new_job(QDMI_Device device) {
    QDMI_Job job = nullptr;
    EXPECT_EQ(QDMI_device_create_job(device, &job), QDMI_SUCCESS);
    if (job != nullptr) {
      jobs.push_back(job);
    }
    const std::string program =
        R"({"pcvl_version":"1.0.0","payload":{"command":"sample_count","max_shots":100}})";
    const void *const input = program.c_str();
    const size_t bytes = program.size() + 1;
    EXPECT_EQ(QDMI_job_set_programs(job, QDMI_PROGRAM_FORMAT_CUSTOM1, 1, &bytes,
                                    &input),
              QDMI_SUCCESS);
    return job;
  }
};

TEST_F(PercevalDriverTest,
       ClientAllocationInitializesDriverAndCanRetry) {
  EXPECT_EQ(QDMI_driver_get_client_abi_version(), QDMI_CLIENT_ABI_VERSION);
  QDMI_Session session = nullptr;
  EXPECT_EQ(QDMI_session_alloc(&session), QDMI_ERROR_FATAL);
  EXPECT_EQ(session, nullptr);
  EXPECT_EQ(loaded[0].references(), 1U);

  write_config(entry(PCVL_TEST_DEVICE_PATH, " perceval.fixture"));
  auto *allocated = allocate();
  ASSERT_NE(allocated, nullptr);
  EXPECT_EQ(set(allocated, QDMI_SESSION_PARAMETER_TOKEN, "fixture-token"),
            QDMI_SUCCESS);
  EXPECT_EQ(set(allocated, QDMI_SESSION_PARAMETER_CUSTOM1,
                "https://configured.invalid"), QDMI_SUCCESS);
  EXPECT_EQ(set(allocated, QDMI_SESSION_PARAMETER_CUSTOM2, "sim:configured"),
            QDMI_SUCCESS);
  ASSERT_EQ(QDMI_session_init(allocated), QDMI_SUCCESS);
  EXPECT_EQ(text(device_read(single_device(allocated), QDMI_DEVICE_PROPERTY_ID)),
            "perceval.fixture");

  EXPECT_EQ(QDMI_driver_init(), QDMI_ERROR_BADSTATE);
  release_sessions();
  EXPECT_EQ(QDMI_driver_shutdown(), QDMI_SUCCESS);
  EXPECT_EQ(QDMI_driver_shutdown(), QDMI_SUCCESS);
  EXPECT_EQ(loaded[0].references(), 1U);
}

TEST_F(PercevalDriverTest,
       FullClientChainQueriesCapabilitiesAndRunsNormalizedJob) {
  init_default_config();
  auto *session = configured_client();
  const auto device = single_device(session);
  EXPECT_EQ(text(device_read(device, QDMI_DEVICE_PROPERTY_NAME)),
            "sim:configured");
  EXPECT_EQ(text(device_read(device, QDMI_DEVICE_PROPERTY_ID)), "device.1");
  EXPECT_EQ(array<size_t>(device_read(device, QDMI_DEVICE_PROPERTY_QUBITSNUM)),
            (std::vector<size_t>{2}));
  const auto sites =
      array<QDMI_Site>(device_read(device, QDMI_DEVICE_PROPERTY_SITES));
  ASSERT_EQ(sites.size(), 2U);
  size_t index = 0;
  EXPECT_EQ(QDMI_device_query_site_property(device, sites[0],
                                            QDMI_SITE_PROPERTY_INDEX,
                                            sizeof(index), &index, nullptr),
            QDMI_SUCCESS);
  EXPECT_EQ(index, 7U);
  const auto operations = array<QDMI_Operation>(
      device_read(device, QDMI_DEVICE_PROPERTY_OPERATIONS));
  ASSERT_EQ(operations.size(), 1U);
  size_t arity = 0;
  EXPECT_EQ(QDMI_device_query_operation_property(
                device, operations[0], 0, nullptr, 0, nullptr,
                QDMI_OPERATION_PROPERTY_QUBITSNUM, sizeof(arity), &arity,
                nullptr),
            QDMI_SUCCESS);
  EXPECT_EQ(arity, 1U);
  auto *job = new_job(device);
  size_t count = 0;
  EXPECT_EQ(QDMI_job_query_property(job, QDMI_JOB_PROPERTY_PROGRAMSNUM,
                                    sizeof(count), &count, nullptr),
            QDMI_SUCCESS);
  EXPECT_EQ(count, 1U);
  EXPECT_EQ(QDMI_job_set_programs(job, QDMI_PROGRAM_FORMAT_CUSTOM1, 2, nullptr,
                                  nullptr),
            QDMI_ERROR_NOTSUPPORTED);
  const auto program = text([job](size_t n, void *out, size_t *required) {
    return QDMI_job_get_program(job, 0, n, out, required);
  });
  ASSERT_FALSE(program.empty());
  EXPECT_EQ(Json::parse(program)["payload"]["max_shots"], 100);
  EXPECT_EQ(QDMI_job_get_program(job, 1, 0, nullptr, nullptr),
            QDMI_ERROR_OUTOFRANGE);
  QDMI_Job retrieved = nullptr;
  EXPECT_EQ(QDMI_session_retrieve_job_by_id(device, "old-job", &retrieved),
            QDMI_ERROR_NOTSUPPORTED);
  EXPECT_EQ(retrieved, nullptr);
  EXPECT_TRUE(runtime.requests.empty());

  const size_t shots = 5;
  ASSERT_EQ(QDMI_job_set_parameter(job, QDMI_JOB_PARAMETER_SHOTSNUM,
                                   sizeof(shots), &shots),
            QDMI_SUCCESS);
  runtime.push(201, R"({"job_id":"client/job"})");
  ASSERT_EQ(QDMI_job_submit(job), QDMI_SUCCESS);
  ASSERT_EQ(runtime.requests.size(), 1U);
  EXPECT_EQ(runtime.requests[0].url, "https://configured.invalid/api/job");
  EXPECT_TRUE(runtime.requests[0].token == "fixture-token");
  ASSERT_TRUE(runtime.requests[0].body.has_value());
  const auto payload = Json::parse(*runtime.requests[0].body);
  EXPECT_EQ(payload["platform_name"], "sim:configured");
  EXPECT_EQ(payload["payload"]["max_shots"], 5);
  runtime.push(200, R"({"status":"waiting"})");
  runtime.push(200, R"({"status":"success"})");
  ASSERT_EQ(QDMI_job_wait(job, 5), QDMI_SUCCESS);
  runtime.push(
      200, Json{{"results", ":PCVL:BSCount:{|1,0,0,1>=2;|0,1,1,0>=3}"}}.dump());
  EXPECT_EQ(QDMI_job_get_results(job, 1, QDMI_JOB_RESULT_HIST_KEYS, 0, nullptr,
                                 nullptr),
            QDMI_ERROR_OUTOFRANGE);
  EXPECT_EQ(text(result_read(job, QDMI_JOB_RESULT_HIST_KEYS)), "01,10");
  EXPECT_EQ(array<size_t>(result_read(job, QDMI_JOB_RESULT_HIST_VALUES)),
            (std::vector<size_t>{2, 3}));
  EXPECT_EQ(
      array<double>(result_read(job, QDMI_JOB_RESULT_PROBABILITIES_DENSE)),
      (std::vector<double>{0, 0.4, 0.6, 0}));
  EXPECT_FALSE(text(result_read(job, QDMI_JOB_RESULT_CUSTOM1)).empty());
  EXPECT_FALSE(text(result_read(job, QDMI_JOB_RESULT_CUSTOM2)).empty());
  EXPECT_EQ(loaded[0].references(), 2U);
}

TEST_F(PercevalDriverTest, LegacyTwoFieldConfigAcceptsClientPercevalSettings) {
  write_config(entry());
  ASSERT_EQ(QDMI_driver_init(), QDMI_SUCCESS);
  auto *session = allocate();
  ASSERT_EQ(set(session, QDMI_SESSION_PARAMETER_TOKEN, "fixture-token"),
            QDMI_SUCCESS);
  ASSERT_EQ(set(session, QDMI_SESSION_PARAMETER_CUSTOM1,
                "https://client.invalid/root"),
            QDMI_SUCCESS);
  ASSERT_EQ(set(session, QDMI_SESSION_PARAMETER_CUSTOM2, "sim:client"),
            QDMI_SUCCESS);
  ASSERT_EQ(
      set(session, QDMI_SESSION_PARAMETER_CUSTOM3, driver_profile().dump()),
      QDMI_SUCCESS);
  ASSERT_EQ(QDMI_session_init(session), QDMI_SUCCESS);
  const auto device = single_device(session);
  EXPECT_EQ(text(device_read(device, QDMI_DEVICE_PROPERTY_NAME)), "sim:client");
  auto *job = new_job(device);
  runtime.push(200, R"({"job_id":"legacy-client"})");
  EXPECT_EQ(QDMI_job_submit(job), QDMI_SUCCESS);
  EXPECT_EQ(runtime.requests.back().url, "https://client.invalid/root/api/job");
  EXPECT_TRUE(runtime.requests.back().token == "fixture-token");
}

TEST_F(PercevalDriverTest, ClientSettingsOverrideConfigurationDefaults) {
  init_default_config();
  auto *session = allocate();
  ASSERT_EQ(set(session, QDMI_SESSION_PARAMETER_TOKEN, "client-token"),
            QDMI_SUCCESS);
  ASSERT_EQ(
      set(session, QDMI_SESSION_PARAMETER_CUSTOM1, "https://override.invalid"),
      QDMI_SUCCESS);
  ASSERT_EQ(set(session, QDMI_SESSION_PARAMETER_CUSTOM2, "sim:override"),
            QDMI_SUCCESS);
  ASSERT_EQ(QDMI_session_init(session), QDMI_SUCCESS);
  const auto device = single_device(session);
  EXPECT_EQ(text(device_read(device, QDMI_DEVICE_PROPERTY_NAME)),
            "sim:override");
  auto *job = new_job(device);
  runtime.push(201, R"({"job_id":"overrides"})");
  ASSERT_EQ(QDMI_job_submit(job), QDMI_SUCCESS);
  EXPECT_EQ(runtime.requests.back().url, "https://override.invalid/api/job");
  EXPECT_TRUE(runtime.requests.back().token == "client-token");
}

TEST_F(PercevalDriverTest,
       QuotedRelativeLibraryAndProfilePathsAreResolvedFromConfigParent) {
  const auto library = directory / "device with spaces.dylib";
  fs::copy_file(PCVL_TEST_DEVICE_PATH, library,
                fs::copy_options::overwrite_existing);
  load_hook(library);
  const auto profile_path = directory / "logical profile.json";
  write_file(profile_path, driver_profile().dump());
  write_config("  # comment before devices\n" +
               entry(fs::path(".") / library.filename(),
                     " " + quote("https://quoted.invalid/root") + " " +
                         quote("sim:with spaces") + " " +
                         quote(profile_path.filename().string())) +
               "  # final comment\n");
  ASSERT_EQ(QDMI_driver_init(), QDMI_SUCCESS);
  auto *session = configured_client(false);
  const auto device = single_device(session);
  EXPECT_EQ(text(device_read(device, QDMI_DEVICE_PROPERTY_NAME)),
            "sim:with spaces");
  EXPECT_EQ(array<size_t>(device_read(device, QDMI_DEVICE_PROPERTY_QUBITSNUM)),
            (std::vector<size_t>{2}));
  EXPECT_TRUE(runtime.requests.empty());
}

TEST_F(PercevalDriverTest,
       TrailingCommentsAndHashWithinQuotedPlatformAreHandled) {
  write_config(entry(fs::path(PCVL_TEST_DEVICE_PATH),
                     " " + quote("https://configured.invalid") + " " +
                         quote("sim:hash#inside") + " # trailing comment"));
  ASSERT_EQ(QDMI_driver_init(), QDMI_SUCCESS);
  auto *session = configured_client(false);
  EXPECT_EQ(
      text(device_read(single_device(session), QDMI_DEVICE_PROPERTY_NAME)),
      "sim:hash#inside");
}

TEST_F(PercevalDriverTest, ClientProfileOverridesConfiguredProfileFile) {
  auto one = driver_profile();
  one["qubits"] = Json::array({one["qubits"][0]});
  one["operations"] = Json::array();
  const auto profile_path = directory / "one.json";
  write_file(profile_path, one.dump());
  write_config(entry(fs::path(PCVL_TEST_DEVICE_PATH),
                     " " + quote("https://configured.invalid") + " " +
                         quote("sim:configured") + " " +
                         quote(profile_path.filename().string())));
  ASSERT_EQ(QDMI_driver_init(), QDMI_SUCCESS);
  auto *session = configured_client();
  EXPECT_EQ(array<size_t>(device_read(single_device(session),
                                      QDMI_DEVICE_PROPERTY_QUBITSNUM)),
            (std::vector<size_t>{2}));
}

TEST_F(PercevalDriverTest, MissingTokenCanBeCorrectedAndInitializationRetried) {
  init_default_config();
  auto *session = allocate();
  EXPECT_EQ(QDMI_session_init(session), QDMI_ERROR_PERMISSIONDENIED);
  EXPECT_EQ(loaded[0].references(), 1U);
  ASSERT_EQ(set(session, QDMI_SESSION_PARAMETER_TOKEN, "fixture-token"),
            QDMI_SUCCESS);
  EXPECT_EQ(QDMI_session_init(session), QDMI_SUCCESS);
  EXPECT_EQ(devices(session).size(), 1U);
}

TEST_F(PercevalDriverTest,
       InvalidClientProfileRollsBackNativeSessionAndAllowsRetry) {
  init_default_config();
  auto *session = allocate();
  ASSERT_EQ(set(session, QDMI_SESSION_PARAMETER_TOKEN, "fixture-token"),
            QDMI_SUCCESS);
  ASSERT_EQ(set(session, QDMI_SESSION_PARAMETER_CUSTOM3, "{}"), QDMI_SUCCESS);
  EXPECT_EQ(QDMI_session_init(session), QDMI_ERROR_INVALIDARGUMENT);
  EXPECT_EQ(loaded[0].references(), 1U);
  size_t bytes = 0;
  EXPECT_EQ(QDMI_session_query_session_property(
                session, QDMI_SESSION_PROPERTY_DEVICES, 0, nullptr, &bytes),
            QDMI_ERROR_BADSTATE);
  ASSERT_EQ(
      set(session, QDMI_SESSION_PARAMETER_CUSTOM3, driver_profile().dump()),
      QDMI_SUCCESS);
  ASSERT_EQ(QDMI_session_init(session), QDMI_SUCCESS);
  EXPECT_EQ(devices(session).size(), 1U);
  EXPECT_EQ(loaded[0].references(), 2U);
}

TEST_F(PercevalDriverTest, MissingEndpointAndPlatformAreNotSilentlyIgnored) {
  write_config(entry());
  ASSERT_EQ(QDMI_driver_init(), QDMI_SUCCESS);
  auto *session = allocate();
  ASSERT_EQ(set(session, QDMI_SESSION_PARAMETER_TOKEN, "fixture-token"),
            QDMI_SUCCESS);
  EXPECT_EQ(QDMI_session_init(session), QDMI_ERROR_BADSTATE);
  EXPECT_EQ(loaded[0].references(), 1U);
  ASSERT_EQ(
      set(session, QDMI_SESSION_PARAMETER_CUSTOM1, "https://client.invalid"),
      QDMI_SUCCESS);
  EXPECT_EQ(QDMI_session_init(session), QDMI_ERROR_BADSTATE);
  EXPECT_EQ(loaded[0].references(), 1U);
  ASSERT_EQ(set(session, QDMI_SESSION_PARAMETER_CUSTOM2, "sim:client"),
            QDMI_SUCCESS);
  EXPECT_EQ(QDMI_session_init(session), QDMI_SUCCESS);
  EXPECT_EQ(devices(session).size(), 1U);
}

TEST_F(PercevalDriverTest,
       NativeSessionInitializationFailureIsPropagatedAndRetryable) {
  init_default_config();
  ASSERT_EQ(loaded[0].finalize(), QDMI_SUCCESS);
  auto *session = allocate();
  ASSERT_EQ(set(session, QDMI_SESSION_PARAMETER_TOKEN, "fixture-token"),
            QDMI_SUCCESS);
  EXPECT_EQ(QDMI_session_init(session), QDMI_ERROR_BADSTATE);
  EXPECT_EQ(loaded[0].references(), 1U);
  ASSERT_EQ(loaded[0].initialize(), QDMI_SUCCESS);
  EXPECT_EQ(QDMI_session_init(session), QDMI_SUCCESS);
  EXPECT_EQ(devices(session).size(), 1U);
}

TEST_F(PercevalDriverTest,
       ActualSessionChangesAndProbesKeepInitializedStateContract) {
  init_default_config();
  auto *session = configured_client();
  EXPECT_EQ(
      set(session, QDMI_SESSION_PARAMETER_CUSTOM1, "https://other.invalid"),
      QDMI_ERROR_BADSTATE);
  EXPECT_EQ(QDMI_session_set_parameter(session, QDMI_SESSION_PARAMETER_CUSTOM2,
                                       0, nullptr),
            QDMI_ERROR_BADSTATE);
  EXPECT_EQ(QDMI_session_init(session), QDMI_ERROR_BADSTATE);
  EXPECT_EQ(devices(session).size(), 1U);
}

TEST_F(PercevalDriverTest,
       ConfigSyntaxErrorsAbortInitializationInsteadOfBeingSkipped) {
  for (const std::string suffix :
       {" PCVL \"\"", " PCVL https://x.invalid sim:x extra file",
        " PCVL \"unterminated", " PCVL!", ""}) {
    write_config(quote(PCVL_TEST_DEVICE_PATH) + suffix + "\n");
    QDMI_Session session = nullptr;
    EXPECT_NE(QDMI_session_alloc(&session), QDMI_SUCCESS);
    EXPECT_EQ(session, nullptr);
    EXPECT_EQ(QDMI_driver_shutdown(), QDMI_SUCCESS);
  }
  init_default_config();
  EXPECT_EQ(devices(configured_client()).size(), 1U);
}

TEST_F(PercevalDriverTest,
       MissingProfileFileFailsBeforePartiallyInitializingDriver) {
  const auto missing = directory / "missing profile.json";
  write_config(entry(fs::path(PCVL_TEST_DEVICE_PATH),
                     " " + quote("https://x.invalid") + " " + quote("sim:x") +
                         " " + quote(missing.filename().string())));
  EXPECT_NE(QDMI_driver_init(), QDMI_SUCCESS);
  write_file(missing, driver_profile().dump());
  ASSERT_EQ(QDMI_driver_init(), QDMI_SUCCESS);
  EXPECT_EQ(devices(configured_client(false)).size(), 1U);
}

TEST_F(PercevalDriverTest, ExtendedConfigurationIsReservedForPercevalPrefix) {
  write_config(quote(PCVL_TEST_DEVICE_PATH) +
               " OTHER https://x.invalid sim:x\n");
  EXPECT_NE(QDMI_driver_init(), QDMI_SUCCESS);
  init_default_config();
  EXPECT_EQ(devices(configured_client()).size(), 1U);
}

TEST_F(PercevalDriverTest, FailedLibraryLoadIsTransactionalAndCanBeRetried) {
  write_config(entry() + quote((directory / "missing.dylib").string()) +
               " PCVL\n");
  QDMI_Session session = nullptr;
  EXPECT_NE(QDMI_session_alloc(&session), QDMI_SUCCESS);
  EXPECT_EQ(session, nullptr);
  EXPECT_EQ(loaded[0].references(), 1U);
  init_default_config();
  EXPECT_EQ(devices(configured_client()).size(), 1U);
}

TEST_F(PercevalDriverTest,
       DuplicateDeviceLibraryEntriesAreRejectedWithoutDoubleCleanup) {
  write_config(entry() + entry());
  EXPECT_NE(QDMI_driver_init(), QDMI_SUCCESS);
  EXPECT_EQ(loaded[0].references(), 1U);
  init_default_config();
  EXPECT_EQ(devices(configured_client()).size(), 1U);
}

TEST_F(PercevalDriverTest,
       MultipleDeviceSessionFailureRollsBackEveryNativeSession) {
  const auto second = directory / "second-device.dylib";
  fs::copy_file(PCVL_TEST_DEVICE_PATH, second,
                fs::copy_options::overwrite_existing);
  load_hook(second);
  ASSERT_EQ(loaded.size(), 2U);
  write_config(entry(fs::path(PCVL_TEST_DEVICE_PATH),
                     " https://configured.invalid sim:first") +
               entry(second));
  ASSERT_EQ(QDMI_driver_init(), QDMI_SUCCESS);
  auto *session = allocate();
  ASSERT_EQ(set(session, QDMI_SESSION_PARAMETER_TOKEN, "fixture-token"),
            QDMI_SUCCESS);
  EXPECT_EQ(QDMI_session_init(session), QDMI_ERROR_BADSTATE);
  EXPECT_EQ(loaded[0].references(), 1U);
  EXPECT_EQ(loaded[1].references(), 1U);
  ASSERT_EQ(
      set(session, QDMI_SESSION_PARAMETER_CUSTOM1, "https://client.invalid"),
      QDMI_SUCCESS);
  ASSERT_EQ(set(session, QDMI_SESSION_PARAMETER_CUSTOM2, "sim:client"),
            QDMI_SUCCESS);
  EXPECT_EQ(QDMI_session_init(session), QDMI_SUCCESS);
  EXPECT_EQ(devices(session).size(), 2U);
  EXPECT_EQ(loaded[0].references(), 2U);
  EXPECT_EQ(loaded[1].references(), 2U);
}

TEST_F(PercevalDriverTest,
       AuthenticationErrorsPropagateFromNativeJobSubmission) {
  init_default_config();
  const auto device = single_device(configured_client());
  auto *job = new_job(device);
  for (const long code : {401L, 403L}) {
    runtime.push(code, "{}");
    EXPECT_EQ(QDMI_job_submit(job), QDMI_ERROR_PERMISSIONDENIED);
  }
  runtime.push(201, R"({"job_id":"retry-after-auth"})");
  EXPECT_EQ(QDMI_job_submit(job), QDMI_SUCCESS);
}

TEST_F(PercevalDriverTest,
       TransportAndServerErrorsPropagateFromNativeMetadataQuery) {
  init_default_config();
  const auto device = single_device(configured_client(false));
  QDMI_Device_Status status = QDMI_DEVICE_STATUS_IDLE;
  runtime.responses.push_back({pcvl::TransportError::Timeout, 0, {}});
  EXPECT_EQ(QDMI_device_query_device_property(device,
                                              QDMI_DEVICE_PROPERTY_STATUS,
                                              sizeof(status), &status, nullptr),
            QDMI_ERROR_TIMEOUT);
  runtime.responses.push_back({pcvl::TransportError::Failure, 0, {}});
  EXPECT_EQ(QDMI_device_query_device_property(device,
                                              QDMI_DEVICE_PROPERTY_STATUS,
                                              sizeof(status), &status, nullptr),
            QDMI_ERROR_FATAL);
  runtime.push(503, "{}");
  EXPECT_EQ(QDMI_device_query_device_property(device,
                                              QDMI_DEVICE_PROPERTY_STATUS,
                                              sizeof(status), &status, nullptr),
            QDMI_ERROR_FATAL);
}

TEST_F(PercevalDriverTest, WaitUsesNativeMonotonicDeadlineThroughTheDriver) {
  init_default_config();
  auto *job = new_job(single_device(configured_client()));
  runtime.push(201, R"({"job_id":"waiting"})");
  ASSERT_EQ(QDMI_job_submit(job), QDMI_SUCCESS);
  runtime.keep_running = true;
  const auto before = runtime.now();
  EXPECT_EQ(QDMI_job_wait(job, 1), QDMI_ERROR_TIMEOUT);
  EXPECT_EQ(runtime.now() - before, 1000ms);
}

TEST_F(PercevalDriverTest, CancelWaitsForNativeConfirmationThroughClientApi) {
  init_default_config();
  auto *job = new_job(single_device(configured_client()));
  runtime.push(201, R"({"job_id":"cancel"})");
  ASSERT_EQ(QDMI_job_submit(job), QDMI_SUCCESS);
  runtime.push(202, "{}");
  runtime.push(200, R"({"status":"cancel_requested"})");
  runtime.push(200, R"({"status":"canceled"})");
  EXPECT_EQ(QDMI_job_cancel(job), QDMI_SUCCESS);
  QDMI_Job_Status status = QDMI_JOB_STATUS_CREATED;
  EXPECT_EQ(QDMI_job_check(job, &status), QDMI_SUCCESS);
  EXPECT_EQ(status, QDMI_JOB_STATUS_CANCELED);
}

TEST_F(PercevalDriverTest, FailedInitializationDoesNotPrintClientToken) {
  init_default_config();
  auto *session = allocate();
  const std::string token = "private-fixture-token-never-log";
  ASSERT_EQ(set(session, QDMI_SESSION_PARAMETER_TOKEN, token), QDMI_SUCCESS);
  ASSERT_EQ(set(session, QDMI_SESSION_PARAMETER_CUSTOM1, "file:///invalid"),
            QDMI_SUCCESS);
  testing::internal::CaptureStderr();
  const int rc = QDMI_session_init(session);
  const auto output = testing::internal::GetCapturedStderr();
  EXPECT_EQ(rc, QDMI_ERROR_INVALIDARGUMENT);
  EXPECT_TRUE(output.find(token) == std::string::npos);
  EXPECT_EQ(loaded[0].references(), 1U);
}

TEST_F(PercevalDriverTest,
       EmptyPercevalTokenDoesNotPublishAnUnauthenticatedDevice) {
  init_default_config();
  auto *session = allocate();
  ASSERT_EQ(
      QDMI_session_set_parameter(session, QDMI_SESSION_PARAMETER_TOKEN, 1, ""),
      QDMI_SUCCESS);
  EXPECT_EQ(QDMI_session_init(session), QDMI_ERROR_PERMISSIONDENIED);
  EXPECT_EQ(loaded[0].references(), 1U);
  ASSERT_EQ(set(session, QDMI_SESSION_PARAMETER_TOKEN, "fixture-token"),
            QDMI_SUCCESS);
  EXPECT_EQ(QDMI_session_init(session), QDMI_SUCCESS);
}

TEST_F(PercevalDriverTest,
       InvalidConfiguredProfilePropagatesThenClientOverrideCanRepairIt) {
  const auto profile_path = directory / "invalid.json";
  write_file(profile_path, "{}");
  write_config(entry(fs::path(PCVL_TEST_DEVICE_PATH),
                     " https://configured.invalid sim:configured " +
                         quote(profile_path.filename().string())));
  ASSERT_EQ(QDMI_driver_init(), QDMI_SUCCESS);
  auto *session = allocate();
  ASSERT_EQ(set(session, QDMI_SESSION_PARAMETER_TOKEN, "fixture-token"),
            QDMI_SUCCESS);
  EXPECT_EQ(QDMI_session_init(session), QDMI_ERROR_INVALIDARGUMENT);
  EXPECT_EQ(loaded[0].references(), 1U);
  ASSERT_EQ(
      set(session, QDMI_SESSION_PARAMETER_CUSTOM3, driver_profile().dump()),
      QDMI_SUCCESS);
  EXPECT_EQ(QDMI_session_init(session), QDMI_SUCCESS);
  EXPECT_EQ(devices(session).size(), 1U);
}

#ifdef CXX_TEST_DEVICE_PATH
TEST_F(PercevalDriverTest, PercevalSettingsAreNotForwardedToLegacyCxxDevice) {
  write_config(entry(fs::path(PCVL_TEST_DEVICE_PATH),
                     " https://configured.invalid sim:configured") +
               quote(CXX_TEST_DEVICE_PATH) + " CXX\n");
  ASSERT_EQ(QDMI_driver_init(), QDMI_SUCCESS);
  auto *session = configured_client();
  const auto values = devices(session);
  ASSERT_EQ(values.size(), 2U);
  size_t perceval_count = 0;
  for (const auto device : values) {
    if (text(device_read(device, QDMI_DEVICE_PROPERTY_NAME)) ==
        "sim:configured") {
      ++perceval_count;
    }
  }
  EXPECT_EQ(perceval_count, 1U);
}
#endif

TEST_F(PercevalDriverTest,
       ZeroLengthOperationArrayAcceptsNonNullZeroSizeBuffer) {
  init_default_config();
  auto *session = allocate();
  ASSERT_EQ(set(session, QDMI_SESSION_PARAMETER_TOKEN, "fixture-token"),
            QDMI_SUCCESS);
  auto profile = driver_profile();
  profile["operations"] = Json::array();
  ASSERT_EQ(set(session, QDMI_SESSION_PARAMETER_CUSTOM3, profile.dump()),
            QDMI_SUCCESS);
  ASSERT_EQ(QDMI_session_init(session), QDMI_SUCCESS);
  const auto device = single_device(session);
  std::byte sentinel{};
  auto *const original = reinterpret_cast<QDMI_Operation>(&sentinel);
  auto *dummy = original;
  size_t required = 999;
  EXPECT_EQ(QDMI_device_query_device_property(
                device, QDMI_DEVICE_PROPERTY_OPERATIONS, 0, &dummy, &required),
            QDMI_SUCCESS);
  EXPECT_EQ(required, 0U);
  EXPECT_EQ(dummy, original);
  EXPECT_TRUE(runtime.requests.empty());
}

TEST_F(PercevalDriverTest, EmptyHistogramAcceptsNonNullZeroSizeValuesBuffer) {
  init_default_config();
  auto *job = new_job(single_device(configured_client()));
  runtime.push(201, R"({"job_id":"empty-counts"})");
  ASSERT_EQ(QDMI_job_submit(job), QDMI_SUCCESS);
  runtime.push(200, R"({"status":"success"})");
  runtime.push(200, Json{{"results", ":PCVL:BSCount:{}"}}.dump());
  size_t dummy = 999;
  size_t required = 999;
  EXPECT_EQ(QDMI_job_get_results(job, 0, QDMI_JOB_RESULT_HIST_VALUES, 0, &dummy,
                                 &required),
            QDMI_SUCCESS);
  EXPECT_EQ(required, 0U);
  EXPECT_EQ(dummy, 999U);
  EXPECT_EQ(text(result_read(job, QDMI_JOB_RESULT_HIST_KEYS)), "");
  EXPECT_EQ(runtime.requests.size(), 3U);
}

TEST_F(PercevalDriverTest, EmptyConfigIsAnErrorAndCanBeRepaired) {
  write_config("");
  EXPECT_EQ(QDMI_driver_init(), QDMI_ERROR_INVALIDARGUMENT);
  QDMI_Session session = nullptr;
  EXPECT_EQ(QDMI_session_alloc(&session), QDMI_ERROR_INVALIDARGUMENT);
  EXPECT_EQ(session, nullptr);
  init_default_config();
  EXPECT_EQ(devices(configured_client()).size(), 1U);
}

TEST_F(PercevalDriverTest,
       ShutdownReclaimsJobsAndSessionsAcrossDeviceLibraries) {
  const auto second = directory / "shutdown-second-device.dylib";
  fs::copy_file(PCVL_TEST_DEVICE_PATH, second,
                fs::copy_options::overwrite_existing);
  load_hook(second);
  ASSERT_EQ(loaded.size(), 2U);
  write_config(entry(fs::path(PCVL_TEST_DEVICE_PATH),
                     " https://configured.invalid sim:first") +
               entry(second, " https://configured.invalid sim:second"));
  ASSERT_EQ(QDMI_driver_init(), QDMI_SUCCESS);
  auto *session = configured_client();
  const auto values = devices(session);
  ASSERT_EQ(values.size(), 2U);
  for (const auto device : values) {
    ASSERT_NE(new_job(device), nullptr);
  }
  EXPECT_EQ(loaded[0].references(), 2U);
  EXPECT_EQ(loaded[1].references(), 2U);
  // Relinquish the client bookkeeping: shutdown must own this cleanup.
  jobs.clear();
  sessions.clear();
  EXPECT_EQ(QDMI_driver_shutdown(), QDMI_SUCCESS);
  EXPECT_EQ(loaded[0].references(), 1U);
  EXPECT_EQ(loaded[1].references(), 1U);
  EXPECT_EQ(QDMI_driver_shutdown(), QDMI_SUCCESS);
}

TEST_F(PercevalDriverTest,
       OversizedProfileIsRejectedBeforeReadingTheCallerBuffer) {
  init_default_config();
  auto *session = allocate();
  constexpr size_t oversized = 16 * 1024 * 1024 + 2;
  // The size guard must reject this before reading past the tiny buffer.
  EXPECT_EQ(QDMI_session_set_parameter(session, QDMI_SESSION_PARAMETER_CUSTOM3,
                                       oversized, "{}"),
            QDMI_ERROR_INVALIDARGUMENT);
  EXPECT_TRUE(runtime.requests.empty());
}

} // namespace

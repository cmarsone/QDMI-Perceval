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

// This executable can submit a real job only after both build-time and runtime
// opt-in. Never use it as part of the offline unit-test suite.
#include "photonic_model.hpp"
#include "qdmi/client.h"
#include "qdmi_example_driver.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <curl/curl.h>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace {
using Json = nlohmann::json;
constexpr int SKIP = 77;
constexpr size_t MAX_INPUT_BYTES = 16 * 1024 * 1024;
constexpr size_t MAX_BUFFER_BYTES = 64 * 1024 * 1024;

struct Failure {
  const char *message;
  int status = QDMI_SUCCESS;
};

void require(bool condition, const char *message) {
  if (!condition) {
    throw Failure{message};
  }
}

void checked(int status, const char *message) {
  if (status != QDMI_SUCCESS) {
    throw Failure{message, status};
  }
}

std::string environment(const char *name) {
  const auto *value = std::getenv(name);
  return value == nullptr ? std::string{} : std::string(value);
}

bool option(const char *name) {
  const auto value = environment(name);
  require(value.empty() || value == "0" || value == "1",
          "Invalid boolean cloud-test option");
  return value == "1";
}

bool valid_text(std::string_view text) {
  return !text.empty() &&
         std::all_of(text.begin(), text.end(),
                     [](unsigned char c) { return c >= 0x20 && c != 0x7f; });
}

Json read_json(const std::string &path) {
  std::ifstream file(path, std::ios::binary);
  require(file.is_open(), "Cannot open a cloud-test input file");
  std::string text;
  std::array<char, 4096> chunk{};
  while (file) {
    file.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
    const auto bytes = static_cast<size_t>(file.gcount());
    require(bytes <= MAX_INPUT_BYTES - text.size(),
            "Cloud-test input exceeds the 16 MiB limit");
    text.append(chunk.data(), bytes);
  }
  require(file.eof() && text.find('\0') == std::string::npos,
          "Cannot read a cloud-test input file");
  auto value = Json::parse(text, nullptr, false);
  require(!value.is_discarded() && value.is_object(),
          "A cloud-test input must be a JSON object");
  return value;
}

bool valid_base_url(const std::string &url) {
  if (!valid_text(url) || url.find_first_of(" ?#") != std::string::npos ||
      (!url.starts_with("https://") && !url.starts_with("http://"))) {
    return false;
  }
  using Url = std::unique_ptr<CURLU, decltype(&curl_url_cleanup)>;
  Url parsed(curl_url(), curl_url_cleanup);
  if (!parsed ||
      curl_url_set(parsed.get(), CURLUPART_URL, url.c_str(), 0) != CURLUE_OK) {
    return false;
  }
  char *host = nullptr;
  if (curl_url_get(parsed.get(), CURLUPART_HOST, &host, 0) != CURLUE_OK) {
    return false;
  }
  const bool has_host = host != nullptr && host[0] != '\0';
  curl_free(host);
  for (const auto part :
       {CURLUPART_USER, CURLUPART_PASSWORD, CURLUPART_OPTIONS}) {
    char *value = nullptr;
    const auto status = curl_url_get(parsed.get(), part, &value, 0);
    curl_free(value);
    if (status == CURLUE_OK) {
      return false;
    }
  }
  return has_host;
}

bool nonempty_string(const Json &value) {
  return value.is_string() && !value.get_ref<const std::string &>().empty() &&
         value.get_ref<const std::string &>().find('\0') == std::string::npos;
}

bool positive_count(const Json &value) {
  if (value.is_number_unsigned()) {
    const auto number = value.get<std::uint64_t>();
    return number > 0 && number <= std::numeric_limits<size_t>::max();
  }
  return value.is_number_integer() && value.get<std::int64_t>() > 0 &&
         static_cast<std::uint64_t>(value.get<std::int64_t>()) <=
             std::numeric_limits<size_t>::max();
}

struct Configuration {
  std::string base_url;
  std::string token;
  std::string platform;
  std::string program;
  std::optional<std::string> profile;
  size_t qubits = 0;
  size_t timeout = 120;
  std::string command;
  bool expect_standard = false;
  bool preflight_only = false;
};

Configuration preflight() {
  Configuration config;
  config.base_url = environment("PCVL_BASE_URL");
  config.token = environment("PCVL_TOKEN");
  config.platform = environment("PCVL_PLATFORM_NAME");
  require(valid_text(config.base_url) && valid_text(config.token) &&
              valid_text(config.platform) &&
              config.token.find(' ') == std::string::npos,
          "Invalid cloud-test connection settings");
  require(valid_base_url(config.base_url), "Invalid cloud-test service URL");
  // Platform names become JSON values; validate UTF-8 before driver operations.
  // Nested exception text is never printed by this executable.
  (void)Json(config.platform).dump();
  config.expect_standard = option("PCVL_EXPECT_STANDARD_RESULTS");
  config.preflight_only = option("PCVL_CLOUD_PREFLIGHT_ONLY");
  const auto timeout = environment("PCVL_CLOUD_TIMEOUT_SECONDS");
  if (!timeout.empty()) {
    const auto parsed = std::from_chars(
        timeout.data(), timeout.data() + timeout.size(), config.timeout);
    require(parsed.ec == std::errc{} &&
                parsed.ptr == timeout.data() + timeout.size() &&
                config.timeout > 0 && config.timeout <= 3600,
            "Cloud-test timeout must be an integer from 1 to 3600 seconds");
  }
  auto program = read_json(environment("PCVL_PAYLOAD_FILE"));
  require(program.contains("pcvl_version") &&
              nonempty_string(program["pcvl_version"]) &&
              program.contains("payload") && program["payload"].is_object() &&
              !program.contains("platform_id"),
          "Invalid cloud-test program envelope");
  const auto &payload = program["payload"];
  require(payload.contains("command") && nonempty_string(payload["command"]) &&
              payload.contains("experiment") &&
              nonempty_string(payload["experiment"]),
          "Cloud-test program requires a command and a serialized experiment");
  config.command = payload["command"].get<std::string>();
  require(config.command == "samples" || config.command == "sample_count" ||
              config.command == "probs",
          "Unsupported cloud-test command");
  if (program.contains("platform_name")) {
    require(nonempty_string(program["platform_name"]) &&
                program["platform_name"].get<std::string>() == config.platform,
            "Cloud-test program platform conflicts with the session");
  }
  for (const auto *field : {"max_shots", "max_samples"}) {
    require(!payload.contains(field) || positive_count(payload[field]),
            "Invalid cloud-test sampling limit");
  }
  config.program = program.dump();
  const auto profile_file = environment("PCVL_PROFILE_FILE");
  if (!profile_file.empty()) {
    auto declaration = read_json(profile_file);
    pcvl::PhotonicProfile profile;
    require(pcvl::parse_photonic_profile(declaration, profile),
            "Invalid cloud-test logical profile");
    config.qubits = profile.qubits.size();
    config.profile = declaration.dump();
  }
  require(!config.expect_standard || config.profile.has_value(),
          "Standard cloud-result checks require PCVL_PROFILE_FILE");
  return config;
}

int replace_environment(const char *name, const char *value) {
#ifdef _WIN32
  return _putenv_s(name, value == nullptr ? "" : value);
#else
  return value == nullptr ? unsetenv(name) : setenv(name, value, 1);
#endif
}

class EnvironmentOverride {
public:
  explicit EnvironmentOverride(const std::filesystem::path &path) {
    if (const auto *previous = std::getenv("QDMI_CONF"); previous != nullptr) {
      previous_ = previous;
    }
    require(replace_environment("QDMI_CONF", path.string().c_str()) == 0,
            "Cannot configure the cloud-test driver environment");
  }
  ~EnvironmentOverride() {
    if (replace_environment("QDMI_CONF",
                            previous_ ? previous_->c_str() : nullptr) != 0) {
      std::cerr << "Cannot restore the driver configuration environment\n";
    }
  }
  EnvironmentOverride(const EnvironmentOverride &) = delete;
  EnvironmentOverride &operator=(const EnvironmentOverride &) = delete;

private:
  std::optional<std::string> previous_;
};

class DriverConfiguration {
public:
  DriverConfiguration() {
    try {
      std::random_device random;
      for (size_t attempt = 0; attempt < 32; ++attempt) {
        const auto name = ".qdmi-perceval-cloud-" + std::to_string(random()) +
                          "-" + std::to_string(random());
        const auto candidate = std::filesystem::current_path() / name;
        std::error_code error;
        if (std::filesystem::create_directory(candidate, error)) {
          directory_ = candidate;
          break;
        }
        require(!error, "Cannot create the temporary driver configuration");
      }
      require(!directory_.empty(),
              "Cannot allocate a unique driver configuration");
      path_ = directory_ / "qdmi.conf";
      std::ofstream file(path_);
      file << std::quoted(
                  std::filesystem::path(PCVL_CLOUD_DEVICE_PATH).string())
           << " PCVL\n";
      file.close();
      require(static_cast<bool>(file),
              "Cannot write the temporary driver configuration");
    } catch (...) {
      if (!directory_.empty()) {
        std::error_code error;
        std::filesystem::remove_all(directory_, error);
      }
      throw;
    }
  }
  ~DriverConfiguration() {
    std::error_code error;
    std::filesystem::remove_all(directory_, error);
  }
  DriverConfiguration(const DriverConfiguration &) = delete;
  DriverConfiguration &operator=(const DriverConfiguration &) = delete;
  const std::filesystem::path &path() const { return path_; }

private:
  std::filesystem::path directory_;
  std::filesystem::path path_;
};

struct Driver {
  bool initialized = false;
  ~Driver() {
    if (initialized && QDMI_driver_shutdown() != QDMI_SUCCESS) {
      std::cerr << "Driver cleanup failed\n";
    }
  }
};
struct Session {
  QDMI_Session handle = nullptr;
  ~Session() {
    if (handle != nullptr) {
      QDMI_session_free(handle);
    }
  }
};
struct Job {
  QDMI_Job handle = nullptr;
  bool submitted = false;
  bool pending = false;
  bool cancellation_attempted = false;
  void cancel_pending() {
    if (handle == nullptr || !submitted || !pending || cancellation_attempted) {
      return;
    }
    cancellation_attempted = true;
    const auto status = QDMI_job_cancel(handle);
    if (status == QDMI_SUCCESS) {
      pending = false;
    } else {
      std::cerr << "Cloud-test cleanup did not confirm cancellation (status "
                << status << ")\n";
    }
  }
  ~Job() {
    cancel_pending();
    if (handle != nullptr) {
      QDMI_job_free(handle);
    }
  }
};

template <class T, class Read> std::vector<T> read_values(Read read) {
  size_t bytes = 0;
  checked(read(0, nullptr, &bytes), "Cloud-test buffer size query failed");
  require(bytes <= MAX_BUFFER_BYTES && bytes % sizeof(T) == 0,
          "Invalid cloud-test output buffer size");
  std::vector<T> values(bytes / sizeof(T));
  size_t actual = bytes;
  checked(read(bytes, values.empty() ? nullptr : values.data(), &actual),
          "Cloud-test data query failed");
  require(actual == bytes, "Cloud-test output changed size during retrieval");
  return values;
}

template <class Read> std::string read_string(Read read) {
  const auto bytes = read_values<char>(read);
  require(!bytes.empty() && bytes.back() == '\0' &&
              std::find(bytes.begin(), bytes.end() - 1, '\0') ==
                  bytes.end() - 1,
          "Invalid cloud-test string output");
  return {bytes.data(), bytes.size() - 1};
}

template <class T>
T device_scalar(QDMI_Device device, QDMI_Device_Property property) {
  const auto values =
      read_values<T>([&](size_t size, void *data, size_t *actual) {
        return QDMI_device_query_device_property(device, property, size, data,
                                                 actual);
      });
  require(values.size() == 1, "Invalid cloud-test scalar property");
  return values.front();
}

template <class T>
std::vector<T> result_values(QDMI_Job job, QDMI_Job_Result result) {
  return read_values<T>([&](size_t size, void *data, size_t *actual) {
    return QDMI_job_get_results(job, 0, result, size, data, actual);
  });
}

std::string result_string(QDMI_Job job, QDMI_Job_Result result) {
  return read_string([&](size_t size, void *data, size_t *actual) {
    return QDMI_job_get_results(job, 0, result, size, data, actual);
  });
}

std::vector<std::string> bitstrings(const std::string &text, size_t qubits,
                                    bool sorted) {
  std::vector<std::string> keys;
  if (text.empty()) {
    return keys;
  }
  size_t begin = 0;
  while (true) {
    const auto comma = text.find(',', begin);
    auto key =
        text.substr(begin, comma == std::string::npos ? comma : comma - begin);
    require(key.size() == qubits &&
                std::all_of(key.begin(), key.end(),
                            [](char c) { return c == '0' || c == '1'; }),
            "Invalid logical bitstring in cloud-test results");
    require(!sorted || keys.empty() || keys.back() < key,
            "Cloud-test keys are not strictly sorted");
    keys.push_back(std::move(key));
    if (comma == std::string::npos) {
      break;
    }
    begin = comma + 1;
  }
  return keys;
}

long double probability_tolerance(const std::vector<double> &probabilities) {
  long double tolerance = 1.e-9L;
  for (auto probability : probabilities) {
    if (probability == 0.) {
      continue;
    }
    size_t exponent = 0;
    while (probability < 1. && exponent < 400) {
      probability *= 10.;
      ++exponent;
    }
    tolerance +=
        exponent <= 3
            ? 5.e-7L
            : 5.e-7L * std::pow(10.L, -static_cast<long double>(exponent));
  }
  return std::min(tolerance, 1.e-4L);
}

void unsupported_result(QDMI_Job job, QDMI_Job_Result result) {
  size_t bytes = 0;
  require(QDMI_job_get_results(job, 0, result, 0, nullptr, &bytes) ==
              QDMI_ERROR_NOTSUPPORTED,
          "Cloud result unexpectedly invented an unsupported representation");
}

void validate_standard(QDMI_Job job, const Configuration &config) {
  const auto keys =
      bitstrings(result_string(job, QDMI_JOB_RESULT_PROBABILITIES_SPARSE_KEYS),
                 config.qubits, true);
  const auto probabilities =
      result_values<double>(job, QDMI_JOB_RESULT_PROBABILITIES_SPARSE_VALUES);
  require(!keys.empty() && keys.size() == probabilities.size(),
          "Inconsistent cloud-test probability buffers");
  long double mass = 0;
  for (const auto probability : probabilities) {
    require(std::isfinite(probability) && probability > 0. && probability <= 1.,
            "Invalid cloud-test probability");
    mass += static_cast<long double>(probability);
  }
  require(std::abs(mass - 1.L) <= probability_tolerance(probabilities),
          "Cloud-test probability mass is inconsistent");
  if (config.command == "probs") {
    unsupported_result(job, QDMI_JOB_RESULT_HIST_KEYS);
    unsupported_result(job, QDMI_JOB_RESULT_SHOTS);
    return;
  }
  const auto histogram_keys = bitstrings(
      result_string(job, QDMI_JOB_RESULT_HIST_KEYS), config.qubits, true);
  const auto counts = result_values<size_t>(job, QDMI_JOB_RESULT_HIST_VALUES);
  require(histogram_keys == keys && counts.size() == keys.size(),
          "Inconsistent cloud-test histogram buffers");
  size_t total = 0;
  for (const auto count : counts) {
    require(count > 0 && count <= std::numeric_limits<size_t>::max() - total,
            "Invalid cloud-test histogram count");
    total += count;
  }
  require(total > 0, "Cloud-test histogram is empty");
  for (size_t i = 0; i < counts.size(); ++i) {
    const auto expected =
        static_cast<double>(counts[i]) / static_cast<double>(total);
    require(std::abs(probabilities[i] - expected) <= 1.e-12,
            "Cloud-test histogram and probabilities disagree");
  }
  if (config.command == "sample_count") {
    unsupported_result(job, QDMI_JOB_RESULT_SHOTS);
    if (config.qubits == 1) {
      const auto zero = histogram_keys.front() == "0" ? counts.front() : 0;
      const auto one = histogram_keys.back() == "1" ? counts.back() : 0;
      std::cout << "QDMI histogram: 0=" << zero << ", 1=" << one << '\n';
    }
    return;
  }
  const auto shots = bitstrings(result_string(job, QDMI_JOB_RESULT_SHOTS),
                                config.qubits, false);
  require(shots.size() == total,
          "Cloud-test shot count and histogram disagree");
  std::map<std::string, size_t> observed;
  for (const auto &shot : shots) {
    ++observed[shot];
  }
  for (size_t i = 0; i < keys.size(); ++i) {
    require(observed[keys[i]] == counts[i],
            "Cloud-test shots and histogram disagree");
  }
}

void run_cloud(const Configuration &config) {
  DriverConfiguration file;
  EnvironmentOverride environment_override(file.path());
  Driver driver;
  checked(QDMI_driver_init(), "Cloud-test driver initialization failed");
  driver.initialized = true;
  {
    Session session;
    checked(QDMI_session_alloc(&session.handle),
            "Cloud-test session allocation failed");
    require(session.handle != nullptr, "Cloud-test session handle is null");
    const auto set = [&](QDMI_Session_Parameter parameter,
                         const std::string &value) {
      checked(QDMI_session_set_parameter(session.handle, parameter,
                                         value.size() + 1, value.c_str()),
              "Cloud-test session configuration failed");
    };
    set(QDMI_SESSION_PARAMETER_TOKEN, config.token);
    set(QDMI_SESSION_PARAMETER_CUSTOM1, config.base_url);
    set(QDMI_SESSION_PARAMETER_CUSTOM2, config.platform);
    if (config.profile) {
      set(QDMI_SESSION_PARAMETER_CUSTOM3, *config.profile);
    }
    checked(QDMI_session_init(session.handle),
            "Cloud-test session initialization failed");
    const auto devices = read_values<QDMI_Device>([&](size_t size, void *data,
                                                      size_t *actual) {
      return QDMI_session_query_session_property(
          session.handle, QDMI_SESSION_PROPERTY_DEVICES, size, data, actual);
    });
    require(devices.size() == 1 && devices.front() != nullptr,
            "Cloud test requires exactly one configured device");
    const auto device = devices.front();
    const auto name = read_string([&](size_t size, void *data, size_t *actual) {
      return QDMI_device_query_device_property(
          device, QDMI_DEVICE_PROPERTY_NAME, size, data, actual);
    });
    require(name == config.platform,
            "Cloud-test device name differs from the session");
    const auto status =
        device_scalar<QDMI_Device_Status>(device, QDMI_DEVICE_PROPERTY_STATUS);
    require(status == QDMI_DEVICE_STATUS_IDLE ||
                status == QDMI_DEVICE_STATUS_BUSY,
            "Cloud-test platform is unavailable for submission");
    if (config.profile) {
      require(device_scalar<size_t>(device, QDMI_DEVICE_PROPERTY_QUBITSNUM) ==
                  config.qubits,
              "Cloud-test logical profile differs from its device view");
    }
    Job job;
    checked(QDMI_device_create_job(device, &job.handle),
            "Cloud-test job allocation failed");
    require(job.handle != nullptr, "Cloud-test job handle is null");
    const size_t program_size = config.program.size() + 1;
    const void *program = config.program.c_str();
    checked(QDMI_job_set_programs(job.handle, QDMI_PROGRAM_FORMAT_CUSTOM1, 1,
                                  &program_size, &program),
            "Cloud-test program configuration failed");
    checked(QDMI_job_submit(job.handle),
            "Cloud-test submission failed; no automatic retry was made");
    job.submitted = true;
    job.pending = true;
    const auto id = read_string([&](size_t size, void *data, size_t *actual) {
      return QDMI_job_query_property(job.handle, QDMI_JOB_PROPERTY_ID, size,
                                     data, actual);
    });
    require(valid_text(id), "Cloud-test submission returned an invalid job ID");
    std::cout << "Submitted cloud job: " << id << '\n';
    const auto wait = QDMI_job_wait(job.handle, config.timeout);
    if (wait == QDMI_ERROR_TIMEOUT) {
      job.cancel_pending();
    } else if (wait == QDMI_SUCCESS) {
      // Wait success guarantees a terminal state, including FAILED/CANCELED.
      job.pending = false;
    }
    checked(wait, "Cloud-test wait failed");
    QDMI_Job_Status final_status{};
    checked(QDMI_job_check(job.handle, &final_status),
            "Cloud-test final status query failed");
    require(final_status == QDMI_JOB_STATUS_DONE,
            "Cloud-test job did not complete successfully");
    const auto raw = result_string(job.handle, QDMI_JOB_RESULT_CUSTOM1);
    require(raw.find('\0') == std::string::npos &&
                Json::parse(raw, nullptr, false).is_object(),
            "Cloud-test raw result is not a JSON object");
    require(!result_string(job.handle, QDMI_JOB_RESULT_CUSTOM2).empty(),
            "Cloud-test serialized result is empty");
    if (config.expect_standard) {
      validate_standard(job.handle, config);
    }
  }
  const auto shutdown = QDMI_driver_shutdown();
  driver.initialized = false;
  checked(shutdown, "Cloud-test driver shutdown failed");
  std::cout << "Cloud test passed\n";
}
} // namespace

int main() {
  // Check every required opt-in before files, driver initialization, or HTTP.
  if (environment("PCVL_RUN_CLOUD_TEST") != "1" ||
      environment("PCVL_BASE_URL").empty() ||
      environment("PCVL_TOKEN").empty() ||
      environment("PCVL_PLATFORM_NAME").empty() ||
      environment("PCVL_PAYLOAD_FILE").empty()) {
    std::cout << "Cloud test skipped: explicit opt-in and required environment "
                 "are missing\n";
    return SKIP;
  }
  try {
    const auto config = preflight();
    if (config.preflight_only) {
      std::cout << "Cloud-test preflight passed; no driver or network "
                   "operation was performed\n";
      return EXIT_SUCCESS;
    }
    run_cloud(config);
    return EXIT_SUCCESS;
  } catch (const Failure &failure) {
    std::cerr << failure.message;
    if (failure.status != QDMI_SUCCESS) {
      std::cerr << " (status " << failure.status << ')';
    }
    std::cerr << '\n';
  } catch (...) {
    // Parser and transport exception text may contain private input values.
    std::cerr << "Unexpected cloud-test failure\n";
  }
  return EXIT_FAILURE;
}

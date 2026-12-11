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

/** @file
 * @brief QDMI Device adapter for the Perceval HTTP API.
 */

#include "pcvl_qdmi/device.h"
#include "photonic_model.hpp"
#include "result_conversion.hpp"
#include "runtime.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <curl/curl.h>
#include <limits>
#include <map>
#include <memory>
#include <new>
#include <nlohmann/json.hpp>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using Json = nlohmann::json;
using Milliseconds = std::chrono::milliseconds;
constexpr Milliseconds REQUEST_TIMEOUT{10000};
constexpr Milliseconds POLL_INTERVAL{1000};
std::atomic_size_t initializations{0};

enum class SessionStatus : unsigned char { Allocated, Initialized };

// Only library initialization is global. Platform and job states are
// independent.
template <class Enum>
bool valid_enum(Enum value, Enum maximum, Enum first_custom, Enum last_custom) {
  const auto raw = static_cast<std::int64_t>(value);
  return (raw >= 0 && raw < static_cast<std::int64_t>(maximum)) ||
         (raw >= static_cast<std::int64_t>(first_custom) &&
          raw <= static_cast<std::int64_t>(last_custom));
}

bool valid_property(QDMI_Device_Property prop) {
  return valid_enum(prop, QDMI_DEVICE_PROPERTY_MAX,
                    QDMI_DEVICE_PROPERTY_CUSTOM1, QDMI_DEVICE_PROPERTY_CUSTOM5);
}

bool terminal(QDMI_Job_Status status) {
  return status == QDMI_JOB_STATUS_DONE || status == QDMI_JOB_STATUS_FAILED ||
         status == QDMI_JOB_STATUS_CANCELED;
}

bool valid_text(std::string_view value) {
  return !value.empty() &&
         std::none_of(value.begin(), value.end(),
                      [](unsigned char c) { return c < 0x20 || c == 0x7f; });
}

std::string parameter_string(size_t size, const void *value) {
  std::string result(static_cast<const char *>(value), size);
  if (!result.empty() && result.back() == '\0') {
    result.pop_back();
  }
  return result;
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
  char *part = nullptr;
  if (curl_url_get(parsed.get(), CURLUPART_HOST, &part, 0) != CURLUE_OK) {
    return false;
  }
  const bool has_host = part != nullptr && part[0] != '\0';
  curl_free(part);
  for (const auto component :
       {CURLUPART_USER, CURLUPART_PASSWORD, CURLUPART_OPTIONS}) {
    part = nullptr;
    const auto rc = curl_url_get(parsed.get(), component, &part, 0);
    curl_free(part);
    if (rc == CURLUE_OK) {
      return false;
    }
  }
  return has_host;
}

std::string encode_path_segment(std::string_view value) {
  if (value == ".") {
    return "%2E";
  }
  if (value == "..") {
    return "%2E%2E";
  }
  constexpr std::string_view hex = "0123456789ABCDEF";
  std::string result;
  for (const char byte : value) {
    const auto c = static_cast<unsigned char>(byte);
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
        (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' ||
        c == '~') {
      result.push_back(static_cast<char>(c));
    } else {
      result.push_back('%');
      result.push_back(hex[c >> 4]);
      result.push_back(hex[c & 0xf]);
    }
  }
  return result;
}

std::optional<Json> parse_object(std::string_view text) {
  // The JSON lexer treats a raw NUL as end-of-input. Reject it explicitly so
  // trailing bytes cannot disappear during parsing (escaped \\u0000 is JSON).
  if (text.find('\0') != std::string_view::npos) {
    return std::nullopt;
  }
  auto value = Json::parse(text.begin(), text.end(), nullptr, false);
  if (value.is_discarded() || !value.is_object()) {
    return std::nullopt;
  }
  return value;
}

std::optional<std::string> json_string(const Json &object,
                                       std::string_view key) {
  const auto it = object.find(std::string(key));
  if (it == object.end() || !it->is_string()) {
    return std::nullopt;
  }
  auto value = it->get<std::string>();
  if (value.empty() || value.find('\0') != std::string::npos) {
    return std::nullopt;
  }
  return value;
}

std::optional<size_t> positive_size(const Json &value) {
  if (value.is_number_unsigned()) {
    const auto number = value.get<std::uint64_t>();
    if (number > 0 && number <= std::numeric_limits<size_t>::max()) {
      return static_cast<size_t>(number);
    }
  } else if (value.is_number_integer()) {
    const auto number = value.get<std::int64_t>();
    if (number > 0 && static_cast<std::uint64_t>(number) <=
                          std::numeric_limits<size_t>::max()) {
      return static_cast<size_t>(number);
    }
  }
  return std::nullopt;
}

int copy_string(const std::string &text, size_t size, void *value,
                size_t *size_ret) {
  if (size_ret != nullptr) {
    *size_ret = text.size() + 1;
  }
  if (value != nullptr) {
    if (size < text.size() + 1) {
      return QDMI_ERROR_INVALIDARGUMENT;
    }
    std::memcpy(value, text.c_str(), text.size() + 1);
  }
  return QDMI_SUCCESS;
}

template <class T>
int copy_scalar(T scalar, size_t size, void *value, size_t *size_ret) {
  if (size_ret != nullptr) {
    *size_ret = sizeof(T);
  }
  if (value != nullptr) {
    if (size < sizeof(T)) {
      return QDMI_ERROR_INVALIDARGUMENT;
    }
    std::memcpy(value, &scalar, sizeof(T));
  }
  return QDMI_SUCCESS;
}

std::optional<QDMI_Job_Status> job_status(std::string_view status) {
  if (status == "waiting") {
    return QDMI_JOB_STATUS_QUEUED;
  }
  if (status == "running" || status == "suspended" ||
      status == "cancel_requested") {
    return QDMI_JOB_STATUS_RUNNING;
  }
  if (status == "success" || status == "completed") {
    return QDMI_JOB_STATUS_DONE;
  }
  if (status == "canceled") {
    return QDMI_JOB_STATUS_CANCELED;
  }
  if (status == "error") {
    return QDMI_JOB_STATUS_FAILED;
  }
  return std::nullopt;
}

std::optional<QDMI_Device_Status> platform_status(std::string_view status) {
  if (status == "available" || status == "idle") {
    return QDMI_DEVICE_STATUS_IDLE;
  }
  if (status == "busy" || status == "running" || status == "calibration") {
    return QDMI_DEVICE_STATUS_BUSY;
  }
  if (status == "maintenance") {
    return QDMI_DEVICE_STATUS_MAINTENANCE;
  }
  if (status == "offline" || status == "unreachable") {
    return QDMI_DEVICE_STATUS_OFFLINE;
  }
  return std::nullopt;
}

int response_error(const pcvl::HttpResponse &response) {
  if (response.error == pcvl::TransportError::Timeout) {
    return QDMI_ERROR_TIMEOUT;
  }
  if (response.error != pcvl::TransportError::None) {
    return QDMI_ERROR_FATAL;
  }
  switch (response.status_code) {
  case 401:
  case 403:
    return QDMI_ERROR_PERMISSIONDENIED;
  case 400:
  case 404:
  case 422:
    return QDMI_ERROR_INVALIDARGUMENT;
  case 409:
    return QDMI_ERROR_BADSTATE;
  default:
    return QDMI_ERROR_FATAL;
  }
}

} // namespace

struct PCVL_QDMI_Site_impl_d {
  pcvl::LogicalQubit qubit;
};

struct PCVL_QDMI_Operation_impl_d {
  pcvl::LogicalOperation operation;
};

struct PCVL_QDMI_Device_Session_impl_d {
  std::string base_url;
  std::string token;
  std::string platform_name;
  std::shared_ptr<pcvl::Runtime> runtime;
  std::optional<Json> platform_details;
  std::string platform_details_raw;
  std::shared_ptr<const pcvl::PhotonicProfile> profile;
  std::vector<std::unique_ptr<PCVL_QDMI_Site_impl_d>> sites;
  std::vector<std::unique_ptr<PCVL_QDMI_Operation_impl_d>> operations;
  bool topology_ready = false;
  SessionStatus status = SessionStatus::Allocated;
};

struct PCVL_QDMI_Device_Job_impl_d {
  // The caller must retain the session until all its jobs have been freed.
  PCVL_QDMI_Device_Session session = nullptr;
  QDMI_Job_Status status = QDMI_JOB_STATUS_CREATED;
  std::string job_id;
  // Keep the copied input for QDMI readback, separate from the RPC body.
  std::string program_input;
  std::string normalized_program;
  std::optional<size_t> shots_override;
  std::optional<size_t> effective_shots;
  std::optional<Json> result_response;
  std::string raw_result_response;
  std::shared_ptr<const pcvl::PhotonicProfile> profile;
  std::map<QDMI_Job_Result, std::vector<std::byte>> converted_results;
  bool refresh_conversion = false;
};

namespace {

pcvl::HttpResponse request(PCVL_QDMI_Device_Session session, std::string method,
                           std::string path,
                           std::optional<std::string> body = std::nullopt,
                           Milliseconds timeout = REQUEST_TIMEOUT) {
  return session->runtime->request({std::move(method), session->base_url + path,
                                    session->token, std::move(body), timeout});
}

int normalize_program(Json &program, PCVL_QDMI_Device_Job job,
                      std::optional<size_t> &shots) {
  if (!json_string(program, "pcvl_version").has_value() ||
      !program.contains("payload") || !program["payload"].is_object() ||
      !json_string(program["payload"], "command").has_value() ||
      program.contains("platform_id")) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  if (program.contains("platform_name")) {
    const auto name = json_string(program, "platform_name");
    if (!name || *name != job->session->platform_name) {
      return QDMI_ERROR_INVALIDARGUMENT;
    }
  }
  program["platform_name"] = job->session->platform_name;
  auto &payload = program["payload"];
  for (const auto *key : {"max_shots", "max_samples"}) {
    if (payload.contains(key) && !positive_size(payload[key]).has_value()) {
      return QDMI_ERROR_INVALIDARGUMENT;
    }
  }
  if (job->shots_override) {
    payload["max_shots"] = *job->shots_override;
  }
  shots = payload.contains("max_shots") ? positive_size(payload["max_shots"])
                                        : std::nullopt;
  return QDMI_SUCCESS;
}

int load_platform(PCVL_QDMI_Device_Session session, bool refresh) {
  if (session->platform_details && !refresh) {
    return QDMI_SUCCESS;
  }
  const auto name = encode_path_segment(session->platform_name);
  auto response =
      request(session, "GET", "/api/platforms/" + name + "/processor");
  if (response.error == pcvl::TransportError::None &&
      (response.status_code == 404 || response.status_code == 405)) {
    response = request(session, "GET", "/api/platform/" + name);
  }
  if (response.error != pcvl::TransportError::None ||
      response.status_code != 200) {
    return response_error(response);
  }
  auto details = parse_object(response.body);
  if (!details) {
    return QDMI_ERROR_FATAL;
  }
  // Commit only a structurally valid response; errors never replace the cache.
  session->platform_details = std::move(*details);
  session->platform_details_raw = std::move(response.body);
  return QDMI_SUCCESS;
}

// Logical profiles are explicit declarations. max_mode_count and native
// acquisition commands alone never imply logical qubits or gates.
int ensure_profile(PCVL_QDMI_Device_Session session) {
  if (session->profile) {
    return QDMI_SUCCESS;
  }
  const auto rc = load_platform(session, false);
  if (rc != QDMI_SUCCESS) {
    return rc;
  }
  const auto &details = *session->platform_details;
  if (!details.contains("specs") || !details["specs"].is_object() ||
      !details["specs"].contains("qdmi")) {
    return QDMI_ERROR_NOTSUPPORTED;
  }
  auto profile = std::make_shared<pcvl::PhotonicProfile>();
  if (!pcvl::parse_photonic_profile(details["specs"]["qdmi"], *profile)) {
    // A malformed remote declaration must be retryable like malformed results.
    session->platform_details.reset();
    session->platform_details_raw.clear();
    return QDMI_ERROR_FATAL;
  }
  session->profile = std::move(profile);
  return QDMI_SUCCESS;
}

int ensure_topology(PCVL_QDMI_Device_Session session) {
  if (session->topology_ready) {
    return QDMI_SUCCESS;
  }
  const auto rc = ensure_profile(session);
  if (rc != QDMI_SUCCESS) {
    return rc;
  }
  std::vector<std::unique_ptr<PCVL_QDMI_Site_impl_d>> sites;
  std::vector<std::unique_ptr<PCVL_QDMI_Operation_impl_d>> operations;
  for (const auto &qubit : session->profile->qubits) {
    auto site = std::make_unique<PCVL_QDMI_Site_impl_d>();
    site->qubit = qubit;
    sites.push_back(std::move(site));
  }
  for (const auto &entry : session->profile->operations) {
    auto operation = std::make_unique<PCVL_QDMI_Operation_impl_d>();
    operation->operation = entry;
    operations.push_back(std::move(operation));
  }
  // Refreshing platform status never rebuilds this snapshot or invalidates
  // handles.
  session->sites = std::move(sites);
  session->operations = std::move(operations);
  session->topology_ready = true;
  return QDMI_SUCCESS;
}

template <class T>
int copy_array(std::span<const T> values, size_t size, void *data,
               size_t *size_ret) {
  const auto bytes = values.size_bytes();
  if (size_ret != nullptr) {
    *size_ret = bytes;
  }
  if (data != nullptr) {
    if (size < bytes) {
      return QDMI_ERROR_INVALIDARGUMENT;
    }
    if (bytes != 0) {
      std::memcpy(data, values.data(), bytes);
    }
  }
  return QDMI_SUCCESS;
}

PCVL_QDMI_Site find_site(PCVL_QDMI_Device_Session session,
                         PCVL_QDMI_Site candidate) {
  const auto it = std::find_if(
      session->sites.begin(), session->sites.end(),
      [candidate](const auto &site) { return site.get() == candidate; });
  return it == session->sites.end() ? nullptr : it->get();
}

PCVL_QDMI_Site site_index(PCVL_QDMI_Device_Session session, size_t index) {
  const auto it = std::find_if(
      session->sites.begin(), session->sites.end(),
      [index](const auto &site) { return site->qubit.index == index; });
  return it == session->sites.end() ? nullptr : it->get();
}

PCVL_QDMI_Operation find_operation(PCVL_QDMI_Device_Session session,
                                   PCVL_QDMI_Operation candidate) {
  const auto it =
      std::find_if(session->operations.begin(), session->operations.end(),
                   [candidate](const auto &operation) {
                     return operation.get() == candidate;
                   });
  return it == session->operations.end() ? nullptr : it->get();
}

bool standard_result(QDMI_Job_Result result) {
  return result == QDMI_JOB_RESULT_SHOTS ||
         result == QDMI_JOB_RESULT_HIST_KEYS ||
         result == QDMI_JOB_RESULT_HIST_VALUES ||
         result == QDMI_JOB_RESULT_PROBABILITIES_DENSE ||
         result == QDMI_JOB_RESULT_PROBABILITIES_SPARSE_KEYS ||
         result == QDMI_JOB_RESULT_PROBABILITIES_SPARSE_VALUES;
}

bool topology_property(QDMI_Device_Property prop) {
  return prop == QDMI_DEVICE_PROPERTY_QUBITSNUM ||
         prop == QDMI_DEVICE_PROPERTY_SITES ||
         prop == QDMI_DEVICE_PROPERTY_OPERATIONS ||
         prop == QDMI_DEVICE_PROPERTY_COUPLINGMAP ||
         prop == QDMI_DEVICE_PROPERTY_DURATIONUNIT ||
         prop == QDMI_DEVICE_PROPERTY_DURATIONSCALEFACTOR;
}

int check_job(PCVL_QDMI_Device_Job job, QDMI_Job_Status *status,
              Milliseconds timeout = REQUEST_TIMEOUT) {
  if (job->status == QDMI_JOB_STATUS_CREATED || terminal(job->status)) {
    *status = job->status;
    return QDMI_SUCCESS;
  }
  const auto response =
      request(job->session, "GET",
              "/api/job/status/" + encode_path_segment(job->job_id),
              std::nullopt, timeout);
  if (response.error != pcvl::TransportError::None ||
      response.status_code != 200) {
    return response_error(response);
  }
  const auto object = parse_object(response.body);
  const auto remote = object ? json_string(*object, "status") : std::nullopt;
  const auto mapped = remote ? job_status(*remote) : std::nullopt;
  if (!mapped) {
    return QDMI_ERROR_FATAL;
  }
  job->status = *mapped;
  *status = *mapped;
  return QDMI_SUCCESS;
}

pcvl::Clock::time_point deadline_after(pcvl::Runtime &runtime, size_t seconds) {
  const auto now = runtime.now();
  const auto max_seconds = std::chrono::duration_cast<std::chrono::seconds>(
      pcvl::Clock::duration::max());
  if (seconds > static_cast<std::uintmax_t>(max_seconds.count())) {
    return pcvl::Clock::time_point::max();
  }
  const auto interval = std::chrono::duration_cast<pcvl::Clock::duration>(
      std::chrono::seconds(static_cast<std::chrono::seconds::rep>(seconds)));
  if (now > pcvl::Clock::time_point::max() - interval) {
    return pcvl::Clock::time_point::max();
  }
  return now + interval;
}

Milliseconds remaining(pcvl::Runtime &runtime,
                       pcvl::Clock::time_point deadline) {
  const auto now = runtime.now();
  if (now >= deadline) {
    return Milliseconds::zero();
  }
  if (now <= pcvl::Clock::time_point::max() - REQUEST_TIMEOUT &&
      deadline >= now + REQUEST_TIMEOUT) {
    return REQUEST_TIMEOUT;
  }
  // Round down so a transport or sleep never receives more than the budget.
  return std::chrono::duration_cast<Milliseconds>(deadline - now);
}

int poll_until_terminal(PCVL_QDMI_Device_Job job,
                        std::optional<pcvl::Clock::time_point> deadline) {
  auto &runtime = *job->session->runtime;
  while (!terminal(job->status)) {
    auto budget = REQUEST_TIMEOUT;
    if (deadline) {
      budget = std::min(budget, remaining(runtime, *deadline));
      if (budget <= Milliseconds::zero()) {
        return QDMI_ERROR_TIMEOUT;
      }
    }
    QDMI_Job_Status status{};
    const auto rc = check_job(job, &status, budget);
    if (deadline && runtime.now() > *deadline) {
      return QDMI_ERROR_TIMEOUT;
    }
    if (rc != QDMI_SUCCESS) {
      return rc;
    }
    if (terminal(status)) {
      return QDMI_SUCCESS;
    }
    auto sleep = POLL_INTERVAL;
    if (deadline) {
      sleep = std::min(sleep, remaining(runtime, *deadline));
    }
    if (sleep <= Milliseconds::zero()) {
      return QDMI_ERROR_TIMEOUT;
    }
    runtime.sleep_for(sleep);
  }
  return QDMI_SUCCESS;
}

bool supported_property(QDMI_Device_Property prop) {
  return topology_property(prop) || prop == QDMI_DEVICE_PROPERTY_NAME ||
         prop == QDMI_DEVICE_PROPERTY_VERSION ||
         prop == QDMI_DEVICE_PROPERTY_LIBRARYVERSION ||
         prop == QDMI_DEVICE_PROPERTY_STATUS ||
         prop == QDMI_DEVICE_PROPERTY_SUPPORTEDPROGRAMFORMATS ||
         (prop >= QDMI_DEVICE_PROPERTY_CUSTOM1 &&
          prop <= QDMI_DEVICE_PROPERTY_CUSTOM5);
}

} // namespace

// No C++ exception may escape the C ABI, including failures in the JSON parser
// or in allocations made by the transport.
#define PCVL_CATCH_ERRORS                                                      \
  catch (const std::bad_alloc &) {                                             \
    return QDMI_ERROR_OUTOFMEM;                                                \
  }                                                                            \
  catch (...) {                                                                \
    return QDMI_ERROR_FATAL;                                                   \
  }

int PCVL_QDMI_device_initialize() try {
  (void)pcvl::make_runtime();
  initializations.fetch_add(1);
  return QDMI_SUCCESS;
}
PCVL_CATCH_ERRORS

int PCVL_QDMI_device_finalize() try {
  auto count = initializations.load();
  while (count != 0 &&
         !initializations.compare_exchange_weak(count, count - 1)) {
  }
  return QDMI_SUCCESS;
}
PCVL_CATCH_ERRORS

int PCVL_QDMI_device_session_alloc(PCVL_QDMI_Device_Session *session) try {
  if (session == nullptr) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  *session = nullptr;
  auto value = std::make_unique<PCVL_QDMI_Device_Session_impl_d>();
  value->runtime = pcvl::make_runtime();
  *session = value.release();
  return QDMI_SUCCESS;
}
PCVL_CATCH_ERRORS

int PCVL_QDMI_device_session_init(PCVL_QDMI_Device_Session session) try {
  if (session == nullptr) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  if (session->status != SessionStatus::Allocated ||
      initializations.load() == 0) {
    return QDMI_ERROR_BADSTATE;
  }
  if (session->token.empty()) {
    return QDMI_ERROR_PERMISSIONDENIED;
  }
  if (session->base_url.empty() || session->platform_name.empty()) {
    return QDMI_ERROR_BADSTATE;
  }
  session->status = SessionStatus::Initialized;
  return QDMI_SUCCESS;
}
PCVL_CATCH_ERRORS

void PCVL_QDMI_device_session_free(PCVL_QDMI_Device_Session session) {
  delete session;
}

int PCVL_QDMI_device_session_set_parameter(PCVL_QDMI_Device_Session session,
                                           QDMI_Device_Session_Parameter param,
                                           size_t size, const void *value) try {
  if (session == nullptr || (value != nullptr && size == 0) ||
      !valid_enum(param, QDMI_DEVICE_SESSION_PARAMETER_MAX,
                  QDMI_DEVICE_SESSION_PARAMETER_CUSTOM1,
                  QDMI_DEVICE_SESSION_PARAMETER_CUSTOM5)) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  const bool supported = param == QDMI_DEVICE_SESSION_PARAMETER_BASEURL ||
                         param == QDMI_DEVICE_SESSION_PARAMETER_TOKEN ||
                         param == QDMI_DEVICE_SESSION_PARAMETER_CUSTOM1 ||
                         param == QDMI_DEVICE_SESSION_PARAMETER_CUSTOM2;
  if (!supported) {
    return QDMI_ERROR_NOTSUPPORTED;
  }
  if (value == nullptr) {
    return QDMI_SUCCESS;
  }
  if (session->status != SessionStatus::Allocated) {
    return QDMI_ERROR_BADSTATE;
  }
  auto text = parameter_string(size, value);
  if (param == QDMI_DEVICE_SESSION_PARAMETER_CUSTOM2) {
    const auto declaration = parse_object(text);
    auto profile = std::make_shared<pcvl::PhotonicProfile>();
    if (!declaration || !pcvl::parse_photonic_profile(*declaration, *profile)) {
      return QDMI_ERROR_INVALIDARGUMENT;
    }
    session->profile = std::move(profile);
    return QDMI_SUCCESS;
  }
  if (!valid_text(text)) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  switch (param) {
  case QDMI_DEVICE_SESSION_PARAMETER_BASEURL:
    if (!valid_base_url(text)) {
      return QDMI_ERROR_INVALIDARGUMENT;
    }
    while (text.ends_with('/')) {
      text.pop_back();
    }
    session->base_url = std::move(text);
    break;
  case QDMI_DEVICE_SESSION_PARAMETER_TOKEN:
    if (text.find(' ') != std::string::npos) {
      return QDMI_ERROR_INVALIDARGUMENT;
    }
    session->token = std::move(text);
    break;
  case QDMI_DEVICE_SESSION_PARAMETER_CUSTOM1:
    try {
      // This string is inserted into every JSON program. Reject invalid UTF-8
      // here, while a failed setter can still leave the session unchanged.
      (void)Json(text).dump();
    } catch (const Json::type_error &) {
      return QDMI_ERROR_INVALIDARGUMENT;
    }
    session->platform_name = std::move(text);
    break;
  default:
    return QDMI_ERROR_NOTSUPPORTED;
  }
  return QDMI_SUCCESS;
}
PCVL_CATCH_ERRORS

int PCVL_QDMI_device_session_create_device_job(PCVL_QDMI_Device_Session session,
                                               PCVL_QDMI_Device_Job *job) try {
  if (session == nullptr || job == nullptr) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  *job = nullptr;
  if (session->status != SessionStatus::Initialized) {
    return QDMI_ERROR_BADSTATE;
  }
  auto value = std::make_unique<PCVL_QDMI_Device_Job_impl_d>();
  value->session = session;
  value->profile = session->profile;
  *job = value.release();
  return QDMI_SUCCESS;
}
PCVL_CATCH_ERRORS

int PCVL_QDMI_device_session_retrieve_device_job_by_id(
    PCVL_QDMI_Device_Session session, const char *job_id,
    PCVL_QDMI_Device_Job *job) {
  if (job != nullptr) {
    *job = nullptr;
  }
  if (session == nullptr || job == nullptr || job_id == nullptr ||
      *job_id == '\0') {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  if (session->status != SessionStatus::Initialized) {
    return QDMI_ERROR_BADSTATE;
  }
  return QDMI_ERROR_NOTSUPPORTED;
}

void PCVL_QDMI_device_job_free(PCVL_QDMI_Device_Job job) { delete job; }

int PCVL_QDMI_device_job_set_programs(PCVL_QDMI_Device_Job job,
                                     QDMI_Program_Format format, size_t count,
                                     const size_t *sizes,
                                     const void *const *programs) try {
  if (job == nullptr || count == 0 ||
      !valid_enum(format, QDMI_PROGRAM_FORMAT_MAX, QDMI_PROGRAM_FORMAT_CUSTOM1,
                  QDMI_PROGRAM_FORMAT_CUSTOM5)) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  if (job->status != QDMI_JOB_STATUS_CREATED) {
    return QDMI_ERROR_BADSTATE;
  }
  if (format != QDMI_PROGRAM_FORMAT_CUSTOM1 || count != 1) {
    return QDMI_ERROR_NOTSUPPORTED;
  }
  if (programs == nullptr) {
    return QDMI_SUCCESS;
  }
  if (sizes == nullptr || sizes[0] == 0 || programs[0] == nullptr) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  const auto *text = static_cast<const char *>(programs[0]);
  if (text[sizes[0] - 1] != '\0') {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  const std::string_view input{text, sizes[0] - 1};
  auto program = parse_object(input);
  if (!program) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  std::optional<size_t> shots;
  const auto rc = normalize_program(*program, job, shots);
  if (rc != QDMI_SUCCESS) {
    return rc;
  }
  auto serialized = program->dump();
  std::string copied(input);
  job->program_input = std::move(copied);
  job->normalized_program = std::move(serialized);
  job->effective_shots = shots;
  return QDMI_SUCCESS;
}
PCVL_CATCH_ERRORS

int PCVL_QDMI_device_job_get_program(PCVL_QDMI_Device_Job job,
                                    size_t program_index, size_t size,
                                    void *data, size_t *size_ret) {
  if (job == nullptr) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  if (job->program_input.empty()) {
    return QDMI_ERROR_BADSTATE;
  }
  if (program_index != 0) {
    return QDMI_ERROR_OUTOFRANGE;
  }
  return copy_string(job->program_input, size, data, size_ret);
}

int PCVL_QDMI_device_job_get_program_status(PCVL_QDMI_Device_Job job,
                                           size_t program_index,
                                           QDMI_Job_Status * /*status*/) {
  if (job == nullptr) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  if (job->program_input.empty()) {
    return QDMI_ERROR_BADSTATE;
  }
  if (program_index != 0) {
    return QDMI_ERROR_OUTOFRANGE;
  }
  return QDMI_ERROR_NOTSUPPORTED;
}

int PCVL_QDMI_device_job_set_parameter(PCVL_QDMI_Device_Job job,
                                       QDMI_Device_Job_Parameter param,
                                       size_t size, const void *value) try {
  if (job == nullptr || (value != nullptr && size == 0) ||
      !valid_enum(param, QDMI_DEVICE_JOB_PARAMETER_MAX,
                  QDMI_DEVICE_JOB_PARAMETER_CUSTOM1,
                  QDMI_DEVICE_JOB_PARAMETER_CUSTOM5)) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  if (param != QDMI_DEVICE_JOB_PARAMETER_SHOTSNUM) {
    return QDMI_ERROR_NOTSUPPORTED;
  }
  if (value == nullptr) {
    return QDMI_SUCCESS;
  }
  if (job->status != QDMI_JOB_STATUS_CREATED) {
    return QDMI_ERROR_BADSTATE;
  }
  if (size != sizeof(size_t)) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  size_t shots = 0;
  std::memcpy(&shots, value, sizeof(shots));
  if (shots == 0) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  // Prepare the complete update before changing the job (strong guarantee).
  if (!job->normalized_program.empty()) {
    auto program = Json::parse(job->normalized_program);
    program["payload"]["max_shots"] = shots;
    job->normalized_program = program.dump();
  }
  job->shots_override = shots;
  job->effective_shots = shots;
  return QDMI_SUCCESS;
}
PCVL_CATCH_ERRORS

int PCVL_QDMI_device_job_query_property(PCVL_QDMI_Device_Job job,
                                        QDMI_Device_Job_Property prop,
                                        size_t size, void *value,
                                        size_t *size_ret) try {
  if (job == nullptr || (value != nullptr && size == 0) ||
      !valid_enum(prop, QDMI_DEVICE_JOB_PROPERTY_MAX,
                  QDMI_DEVICE_JOB_PROPERTY_CUSTOM1,
                  QDMI_DEVICE_JOB_PROPERTY_CUSTOM5)) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  switch (prop) {
  case QDMI_DEVICE_JOB_PROPERTY_ID:
    if (job->job_id.empty() && (value != nullptr || size_ret != nullptr)) {
      return QDMI_ERROR_BADSTATE;
    }
    return copy_string(job->job_id, size, value, size_ret);
  case QDMI_DEVICE_JOB_PROPERTY_PROGRAMFORMAT:
    return job->program_input.empty()
               ? QDMI_ERROR_BADSTATE
               : copy_scalar(QDMI_PROGRAM_FORMAT_CUSTOM1, size, value, size_ret);
  case QDMI_DEVICE_JOB_PROPERTY_PROGRAMSNUM:
    return job->program_input.empty()
               ? QDMI_ERROR_BADSTATE
               : copy_scalar(size_t{1}, size, value, size_ret);
  case QDMI_DEVICE_JOB_PROPERTY_SHOTSNUM:
    if (!job->effective_shots) {
      return (value == nullptr && size_ret == nullptr)
                 ? QDMI_SUCCESS
                 : QDMI_ERROR_NOTSUPPORTED;
    }
    return copy_scalar(*job->effective_shots, size, value, size_ret);
  default:
    return QDMI_ERROR_NOTSUPPORTED;
  }
}
PCVL_CATCH_ERRORS

int PCVL_QDMI_device_job_submit(PCVL_QDMI_Device_Job job) try {
  if (job == nullptr) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  if (job->status != QDMI_JOB_STATUS_CREATED ||
      job->normalized_program.empty()) {
    return QDMI_ERROR_BADSTATE;
  }
  const auto response = request(job->session, "POST", "/api/job",
                                job->normalized_program);
  if (response.error != pcvl::TransportError::None ||
      (response.status_code != 200 && response.status_code != 201 &&
       response.status_code != 202)) {
    return response_error(response);
  }
  const auto object = parse_object(response.body);
  const auto id = object ? json_string(*object, "job_id") : std::nullopt;
  if (!id) {
    return QDMI_ERROR_FATAL;
  }
  job->job_id = *id;
  job->status = QDMI_JOB_STATUS_SUBMITTED;
  return QDMI_SUCCESS;
}
PCVL_CATCH_ERRORS

int PCVL_QDMI_device_job_check(PCVL_QDMI_Device_Job job,
                               QDMI_Job_Status *status) try {
  if (job == nullptr || status == nullptr) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  return check_job(job, status);
}
PCVL_CATCH_ERRORS

int PCVL_QDMI_device_job_wait(PCVL_QDMI_Device_Job job, size_t timeout) try {
  if (job == nullptr) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  if (job->status == QDMI_JOB_STATUS_CREATED) {
    return QDMI_ERROR_BADSTATE;
  }
  const auto deadline =
      timeout == 0
          ? std::nullopt
          : std::optional{deadline_after(*job->session->runtime, timeout)};
  return poll_until_terminal(job, deadline);
}
PCVL_CATCH_ERRORS

int PCVL_QDMI_device_job_cancel(PCVL_QDMI_Device_Job job) try {
  if (job == nullptr) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  if (job->status == QDMI_JOB_STATUS_DONE ||
      job->status == QDMI_JOB_STATUS_FAILED) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  if (job->status == QDMI_JOB_STATUS_CANCELED) {
    return QDMI_SUCCESS;
  }
  if (job->status == QDMI_JOB_STATUS_CREATED) {
    return QDMI_ERROR_BADSTATE;
  }
  auto &runtime = *job->session->runtime;
  const auto deadline = deadline_after(runtime, 10);
  const auto response =
      request(job->session, "POST",
              "/api/job/cancel/" + encode_path_segment(job->job_id),
              std::nullopt, remaining(runtime, deadline));
  if (runtime.now() >= deadline) {
    return QDMI_ERROR_TIMEOUT;
  }
  if (response.error != pcvl::TransportError::None ||
      (response.status_code != 200 && response.status_code != 202 &&
       response.status_code != 204)) {
    return response_error(response);
  }
  const auto rc = poll_until_terminal(job, deadline);
  if (rc != QDMI_SUCCESS) {
    return rc;
  }
  if (job->status == QDMI_JOB_STATUS_DONE) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  return job->status == QDMI_JOB_STATUS_CANCELED ? QDMI_SUCCESS
                                                 : QDMI_ERROR_FATAL;
}
PCVL_CATCH_ERRORS

int PCVL_QDMI_device_job_get_results(PCVL_QDMI_Device_Job job,
                                     size_t program_index,
                                     QDMI_Job_Result result, size_t size,
                                     void *data, size_t *size_ret) try {
  if (job == nullptr ||
      !valid_enum(result, QDMI_JOB_RESULT_MAX, QDMI_JOB_RESULT_CUSTOM1,
                  QDMI_JOB_RESULT_CUSTOM5)) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  if (job->program_input.empty() || program_index != 0) {
    return QDMI_ERROR_OUTOFRANGE;
  }
  const bool converted = standard_result(result);
  if (!converted && result != QDMI_JOB_RESULT_CUSTOM1 &&
      result != QDMI_JOB_RESULT_CUSTOM2) {
    return QDMI_ERROR_NOTSUPPORTED;
  }
  if (data == nullptr && size_ret == nullptr) {
    return job->status == QDMI_JOB_STATUS_DONE ? QDMI_SUCCESS
                                              : QDMI_ERROR_BADSTATE;
  }
  QDMI_Job_Status status{};
  const auto rc = check_job(job, &status);
  if (rc != QDMI_SUCCESS) {
    return rc;
  }
  if (status != QDMI_JOB_STATUS_DONE) {
    return QDMI_ERROR_BADSTATE;
  }
  if (converted && !job->profile) {
    const auto profile_rc = ensure_profile(job->session);
    if (profile_rc != QDMI_SUCCESS) {
      return profile_rc;
    }
    job->profile = job->session->profile;
  }
  if (const auto cached = job->converted_results.find(result);
      converted && cached != job->converted_results.end()) {
    return copy_array<std::byte>(cached->second, size, data, size_ret);
  }
  const bool incompatible_raw = result == QDMI_JOB_RESULT_CUSTOM2 &&
                                job->result_response &&
                                !json_string(*job->result_response, "results");
  if (!job->result_response || incompatible_raw ||
      (converted && job->refresh_conversion)) {
    auto response =
        request(job->session, "GET",
                "/api/job/result/" + encode_path_segment(job->job_id));
    if (response.error != pcvl::TransportError::None ||
        response.status_code != 200) {
      return response_error(response);
    }
    auto object = parse_object(response.body);
    if (!object || (result == QDMI_JOB_RESULT_CUSTOM2 &&
                    !json_string(*object, "results"))) {
      return QDMI_ERROR_FATAL;
    }
    job->result_response = std::move(*object);
    job->raw_result_response = std::move(response.body);
    job->converted_results.clear();
    job->refresh_conversion = false;
  }
  if (result == QDMI_JOB_RESULT_CUSTOM1) {
    return copy_string(job->raw_result_response, size, data, size_ret);
  }
  if (converted) {
    std::vector<std::byte> output;
    const auto conversion_rc = pcvl::convert_result(
        *job->result_response, *job->profile, result, output);
    if (conversion_rc != QDMI_SUCCESS) {
      if (conversion_rc == QDMI_ERROR_FATAL) {
        // Keep the valid raw JSON available to CUSTOM1/2. Only a subsequent
        // conversion fetches a replacement, so callers can inspect the error.
        job->refresh_conversion = true;
        job->converted_results.clear();
      }
      return conversion_rc;
    }
    auto [it, inserted] =
        job->converted_results.emplace(result, std::move(output));
    (void)inserted;
    return copy_array<std::byte>(it->second, size, data, size_ret);
  }
  const auto serialized = json_string(*job->result_response, "results");
  if (!serialized) {
    return QDMI_ERROR_FATAL;
  }
  return copy_string(*serialized, size, data, size_ret);
}
PCVL_CATCH_ERRORS

int PCVL_QDMI_device_session_query_device_property(
    PCVL_QDMI_Device_Session session, QDMI_Device_Property prop, size_t size,
    void *value, size_t *size_ret) try {
  if (session == nullptr || !valid_property(prop)) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  if (session->status != SessionStatus::Initialized) {
    return QDMI_ERROR_BADSTATE;
  }
  if (!supported_property(prop)) {
    return QDMI_ERROR_NOTSUPPORTED;
  }
  if (value == nullptr && size_ret == nullptr) {
    return QDMI_SUCCESS;
  }
  switch (prop) {
  case QDMI_DEVICE_PROPERTY_NAME:
    return copy_string(session->platform_name, size, value, size_ret);
  case QDMI_DEVICE_PROPERTY_VERSION:
    return copy_string(PCVL_QDMI_DEVICE_VERSION, size, value, size_ret);
  case QDMI_DEVICE_PROPERTY_LIBRARYVERSION:
    return copy_string(QDMI_VERSION, size, value, size_ret);
  case QDMI_DEVICE_PROPERTY_SUPPORTEDPROGRAMFORMATS:
    return copy_scalar(QDMI_PROGRAM_FORMAT_CUSTOM1, size, value, size_ret);
  case QDMI_DEVICE_PROPERTY_STATUS: {
    if (value == nullptr) {
      return copy_scalar(QDMI_DEVICE_STATUS_OFFLINE, size, value, size_ret);
    }
    if (size < sizeof(QDMI_Device_Status)) {
      return QDMI_ERROR_INVALIDARGUMENT;
    }
    const auto rc = load_platform(session, true);
    if (rc != QDMI_SUCCESS) {
      return rc;
    }
    const auto remote = json_string(*session->platform_details, "status");
    const auto mapped = remote ? platform_status(*remote) : std::nullopt;
    if (!mapped) {
      return QDMI_ERROR_FATAL;
    }
    return copy_scalar(*mapped, size, value, size_ret);
  }
  default:
    break;
  }
  if (topology_property(prop)) {
    const auto rc = ensure_topology(session);
    if (rc != QDMI_SUCCESS) {
      return rc;
    }
    switch (prop) {
    case QDMI_DEVICE_PROPERTY_QUBITSNUM:
      return copy_scalar(session->sites.size(), size, value, size_ret);
    case QDMI_DEVICE_PROPERTY_SITES: {
      std::vector<PCVL_QDMI_Site> handles;
      for (const auto &site : session->sites) {
        handles.push_back(site.get());
      }
      return copy_array<PCVL_QDMI_Site>(handles, size, value, size_ret);
    }
    case QDMI_DEVICE_PROPERTY_OPERATIONS: {
      std::vector<PCVL_QDMI_Operation> handles;
      for (const auto &operation : session->operations) {
        handles.push_back(operation.get());
      }
      return copy_array<PCVL_QDMI_Operation>(handles, size, value, size_ret);
    }
    case QDMI_DEVICE_PROPERTY_COUPLINGMAP: {
      std::set<std::pair<size_t, size_t>> pairs;
      for (const auto &operation : session->profile->operations) {
        if (operation.qubits_num == 2) {
          for (const auto &tuple : operation.sites) {
            pairs.emplace(tuple[0], tuple[1]);
          }
        }
      }
      std::vector<PCVL_QDMI_Site> handles;
      for (const auto &[first, second] : pairs) {
        handles.push_back(site_index(session, first));
        handles.push_back(site_index(session, second));
      }
      return copy_array<PCVL_QDMI_Site>(handles, size, value, size_ret);
    }
    case QDMI_DEVICE_PROPERTY_DURATIONUNIT:
      return session->profile->duration_unit
                 ? copy_string(*session->profile->duration_unit, size, value,
                               size_ret)
                 : QDMI_ERROR_NOTSUPPORTED;
    case QDMI_DEVICE_PROPERTY_DURATIONSCALEFACTOR:
      return session->profile->duration_unit
                 ? copy_scalar(session->profile->duration_scale_factor, size,
                               value, size_ret)
                 : QDMI_ERROR_NOTSUPPORTED;
    default:
      return QDMI_ERROR_NOTSUPPORTED;
    }
  }
  const auto rc = load_platform(session, false);
  if (rc != QDMI_SUCCESS) {
    return rc;
  }
  const auto &details = *session->platform_details;
  const Json *selected = nullptr;
  switch (prop) {
  case QDMI_DEVICE_PROPERTY_CUSTOM1:
    if (details.contains("specs")) {
      selected = &details["specs"];
    }
    break;
  case QDMI_DEVICE_PROPERTY_CUSTOM2:
    if (details.contains("perfs")) {
      selected = &details["perfs"];
    }
    break;
  case QDMI_DEVICE_PROPERTY_CUSTOM3:
    return copy_string(session->platform_details_raw, size, value, size_ret);
  case QDMI_DEVICE_PROPERTY_CUSTOM4:
  case QDMI_DEVICE_PROPERTY_CUSTOM5:
    if (details.contains("specs") && details["specs"].is_object()) {
      const auto *key = prop == QDMI_DEVICE_PROPERTY_CUSTOM4
                            ? "specific_circuit"
                            : "architecture";
      if (details["specs"].contains(key)) {
        selected = &details["specs"][key];
      }
    }
    break;
  default:
    return QDMI_ERROR_NOTSUPPORTED;
  }
  if (selected == nullptr || selected->is_null()) {
    return QDMI_ERROR_NOTSUPPORTED;
  }
  return copy_string(selected->dump(), size, value, size_ret);
}
PCVL_CATCH_ERRORS

int PCVL_QDMI_device_session_query_site_property(
    PCVL_QDMI_Device_Session session, PCVL_QDMI_Site site,
    QDMI_Site_Property prop, size_t size, void *value, size_t *size_ret) try {
  if (session == nullptr || site == nullptr ||
      !valid_enum(prop, QDMI_SITE_PROPERTY_MAX, QDMI_SITE_PROPERTY_CUSTOM1,
                  QDMI_SITE_PROPERTY_CUSTOM5)) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  if (session->status != SessionStatus::Initialized) {
    return QDMI_ERROR_BADSTATE;
  }
  const auto owned = find_site(session, site);
  if (owned == nullptr) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  switch (prop) {
  case QDMI_SITE_PROPERTY_INDEX:
    return copy_scalar(owned->qubit.index, size, value, size_ret);
  case QDMI_SITE_PROPERTY_ISZONE:
    return copy_scalar(false, size, value, size_ret);
  case QDMI_SITE_PROPERTY_CUSTOM1:
    return copy_array<size_t>(owned->qubit.modes, size, value, size_ret);
  default:
    return QDMI_ERROR_NOTSUPPORTED;
  }
}
PCVL_CATCH_ERRORS

int PCVL_QDMI_device_session_query_operation_property(
    PCVL_QDMI_Device_Session session, PCVL_QDMI_Operation operation,
    size_t num_sites, const PCVL_QDMI_Site *sites, size_t num_params,
    const double *params, QDMI_Operation_Property prop, size_t size,
    void *value, size_t *size_ret) try {
  if (session == nullptr || operation == nullptr ||
      !valid_enum(prop, QDMI_OPERATION_PROPERTY_MAX,
                  QDMI_OPERATION_PROPERTY_CUSTOM1,
                  QDMI_OPERATION_PROPERTY_CUSTOM5)) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  if (session->status != SessionStatus::Initialized) {
    return QDMI_ERROR_BADSTATE;
  }
  const auto owned = find_operation(session, operation);
  if (owned == nullptr) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  const auto &description = owned->operation;
  if (sites != nullptr) {
    if (num_sites != description.qubits_num) {
      return QDMI_ERROR_INVALIDARGUMENT;
    }
    std::vector<size_t> tuple;
    std::set<size_t> unique;
    for (size_t i = 0; i < num_sites; ++i) {
      const auto site = find_site(session, sites[i]);
      if (site == nullptr || !unique.insert(site->qubit.index).second) {
        return QDMI_ERROR_INVALIDARGUMENT;
      }
      tuple.push_back(site->qubit.index);
    }
    if (std::find(description.sites.begin(), description.sites.end(), tuple) ==
        description.sites.end()) {
      return QDMI_ERROR_NOTSUPPORTED;
    }
  }
  if (params != nullptr) {
    if (num_params != description.parameters_num) {
      return QDMI_ERROR_INVALIDARGUMENT;
    }
    for (size_t i = 0; i < num_params; ++i) {
      if (!std::isfinite(params[i])) {
        return QDMI_ERROR_INVALIDARGUMENT;
      }
    }
  }
  switch (prop) {
  case QDMI_OPERATION_PROPERTY_NAME:
    return copy_string(description.name, size, value, size_ret);
  case QDMI_OPERATION_PROPERTY_QUBITSNUM:
    return copy_scalar(description.qubits_num, size, value, size_ret);
  case QDMI_OPERATION_PROPERTY_PARAMETERSNUM:
    return copy_scalar(description.parameters_num, size, value, size_ret);
  case QDMI_OPERATION_PROPERTY_ISZONED:
    return copy_scalar(false, size, value, size_ret);
  case QDMI_OPERATION_PROPERTY_FIDELITY:
    return description.fidelity
               ? copy_scalar(*description.fidelity, size, value, size_ret)
               : QDMI_ERROR_NOTSUPPORTED;
  case QDMI_OPERATION_PROPERTY_DURATION:
    return description.duration
               ? copy_scalar(*description.duration, size, value, size_ret)
               : QDMI_ERROR_NOTSUPPORTED;
  case QDMI_OPERATION_PROPERTY_SITES: {
    std::vector<PCVL_QDMI_Site> handles;
    for (const auto &tuple : description.sites) {
      for (const auto index : tuple) {
        handles.push_back(site_index(session, index));
      }
    }
    return copy_array<PCVL_QDMI_Site>(handles, size, value, size_ret);
  }
  default:
    return QDMI_ERROR_NOTSUPPORTED;
  }
}
PCVL_CATCH_ERRORS

#undef PCVL_CATCH_ERRORS

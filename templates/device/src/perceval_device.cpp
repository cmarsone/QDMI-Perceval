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
 * @brief Template device implementation backed by the Perceval RPC endpoints.
 */

#include "enum_strings.hpp"
#include "pcvl_qdmi/device.h"

#include <array>
#include <cctype>
#include <chrono>
#include <cstring>
#include <ctime>
#include <curl/curl.h>
#include <iostream>
#include <new>
#include <optional>
#include <regex>
#include <string>
#include <string_view>
#include <thread>

namespace {

enum class PCVL_QDMI_DEVICE_SESSION_STATUS : unsigned char { ALLOCATED, INITIALIZED };

struct HttpResponse {
  long status_code = 0;
  std::string body;
};

struct PCVL_QDMI_Device_State {
  QDMI_Device_Status status = QDMI_DEVICE_STATUS_OFFLINE;
};

PCVL_QDMI_Device_State *PCVL_QDMI_get_device_state() {
  static PCVL_QDMI_Device_State state;
  return &state;
}

void PCVL_QDMI_set_device_status(const QDMI_Device_Status status) {
  PCVL_QDMI_get_device_state()->status = status;
}

size_t write_callback(char *ptr, size_t size, size_t nmemb, void *userdata) {
  const auto byte_count = size * nmemb;
  auto *buffer = static_cast<std::string *>(userdata);
  buffer->append(ptr, byte_count);
  return byte_count;
}

std::string join_url(std::string_view base, std::string_view path) {
  std::string url(base);
  while (!url.empty() && url.back() == '/') {
    url.pop_back();
  }
  url.append(path);
  return url;
}

std::optional<std::string> url_encode(std::string_view input) {
  auto *curl = curl_easy_init();
  if (curl == nullptr) {
    return std::nullopt;
  }
  char *escaped =
      curl_easy_escape(curl, std::string(input).c_str(), static_cast<int>(input.size()));
  if (escaped == nullptr) {
    curl_easy_cleanup(curl);
    return std::nullopt;
  }
  std::string result(escaped);
  curl_free(escaped);
  curl_easy_cleanup(curl);
  return result;
}

bool http_request(std::string_view method, std::string_view url,
                  std::string_view token, std::optional<std::string_view> body,
                  HttpResponse &response) {
  response = {};
  auto *curl = curl_easy_init();
  if (curl == nullptr) {
    return false;
  }

  curl_slist *headers = nullptr;
  const std::string auth_header = "Authorization: Bearer " + std::string(token);
  const std::string url_string(url);
  headers = curl_slist_append(headers, auth_header.c_str());
  headers = curl_slist_append(headers, "Accept: application/json");
  if (body.has_value()) {
    headers = curl_slist_append(headers, "Content-Type: application/json");
  }

  curl_easy_setopt(curl, CURLOPT_URL, url_string.c_str());
  curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
  curl_easy_setopt(curl, CURLOPT_TIMEOUT, 10L);
  curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_callback);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response.body);

  if (method == "POST") {
    curl_easy_setopt(curl, CURLOPT_POST, 1L);
    const auto *payload = body.has_value() ? body->data() : "";
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, payload);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE,
                     static_cast<long>(body.has_value() ? body->size() : 0));
  }

  const auto rc = curl_easy_perform(curl);
  curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &response.status_code);

  curl_slist_free_all(headers);
  curl_easy_cleanup(curl);
  return rc == CURLE_OK;
}

std::string regex_escape(std::string_view input) {
  static const std::regex chars(R"([-[\]{}()*+?.,\^$|#\s])");
  return std::regex_replace(std::string(input), chars, R"(\$&)");
}

std::optional<std::string> extract_json_string(const std::string &json,
                                               std::string_view field) {
  const std::regex pattern("\"" + regex_escape(field) +
                           R"(\"\s*:\s*\"((?:\\.|[^\"\\])*)\")");
  std::smatch match;
  if (!std::regex_search(json, match, pattern) || match.size() < 2) {
    return std::nullopt;
  }

  std::string value = match[1].str();
  std::string unescaped;
  unescaped.reserve(value.size());
  for (size_t i = 0; i < value.size(); ++i) {
    if (value[i] != '\\') {
      unescaped.push_back(value[i]);
      continue;
    }
    if (i + 1 >= value.size()) {
      break;
    }
    ++i;
    switch (value[i]) {
    case '"':
    case '\\':
    case '/':
      unescaped.push_back(value[i]);
      break;
    case 'b':
      unescaped.push_back('\b');
      break;
    case 'f':
      unescaped.push_back('\f');
      break;
    case 'n':
      unescaped.push_back('\n');
      break;
    case 'r':
      unescaped.push_back('\r');
      break;
    case 't':
      unescaped.push_back('\t');
      break;
    default:
      unescaped.push_back(value[i]);
      break;
    }
  }
  return unescaped;
}

std::optional<size_t> find_json_value_start(const std::string &json,
                                            std::string_view field) {
  const std::regex pattern("\"" + regex_escape(field) + R"(\"\s*:\s*)");
  std::smatch match;
  if (!std::regex_search(json, match, pattern)) {
    return std::nullopt;
  }
  return match.position() + match.length();
}

std::optional<std::string> extract_json_value(const std::string &json,
                                              std::string_view field) {
  const auto start_opt = find_json_value_start(json, field);
  if (!start_opt.has_value()) {
    return std::nullopt;
  }

  size_t start = *start_opt;
  while (start < json.size() &&
         std::isspace(static_cast<unsigned char>(json[start])) != 0) {
    ++start;
  }
  if (start >= json.size()) {
    return std::nullopt;
  }

  const auto first = json[start];
  if (first == '"') {
    size_t pos = start + 1;
    bool escaped = false;
    while (pos < json.size()) {
      const char current = json[pos];
      if (!escaped && current == '"') {
        return json.substr(start, pos - start + 1);
      }
      escaped = (!escaped && current == '\\');
      if (escaped && current != '\\') {
        escaped = false;
      }
      ++pos;
    }
    return std::nullopt;
  }

  if (first == '{' || first == '[') {
    const char open = first;
    const char close = (first == '{') ? '}' : ']';
    int depth = 0;
    bool in_string = false;
    bool escaped = false;
    for (size_t pos = start; pos < json.size(); ++pos) {
      const char current = json[pos];
      if (in_string) {
        if (!escaped && current == '"') {
          in_string = false;
        }
        escaped = (!escaped && current == '\\');
        if (escaped && current != '\\') {
          escaped = false;
        }
        continue;
      }
      if (current == '"') {
        in_string = true;
        escaped = false;
        continue;
      }
      if (current == open) {
        ++depth;
      } else if (current == close) {
        --depth;
        if (depth == 0) {
          return json.substr(start, pos - start + 1);
        }
      }
    }
    return std::nullopt;
  }

  size_t pos = start;
  while (pos < json.size() && json[pos] != ',' && json[pos] != '}') {
    ++pos;
  }
  return json.substr(start, pos - start);
}

int copy_string_result(const std::string &value, size_t size, void *data,
                       size_t *size_ret) {
  if (size_ret != nullptr) {
    *size_ret = value.size() + 1;
  }
  if (data == nullptr) {
    return QDMI_SUCCESS;
  }
  if (size < value.size() + 1) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  std::memcpy(data, value.c_str(), value.size() + 1);
  return QDMI_SUCCESS;
}

std::string to_parameter_string(size_t size, const void *value) {
  std::string result(static_cast<const char *>(value), size);
  if (!result.empty() && result.back() == '\0') {
    result.pop_back();
  }
  return result;
}

QDMI_Job_Status map_perceval_job_status(std::string_view status) {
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
  return QDMI_JOB_STATUS_SUBMITTED;
}

QDMI_Device_Status map_platform_status(std::string_view status) {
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
  return PCVL_QDMI_get_device_state()->status;
}

constexpr std::array SUPPORTED_PROGRAM_FORMATS = {
    QDMI_PROGRAM_FORMAT_CUSTOM1,
};

} // namespace

struct PCVL_QDMI_Device_Session_impl_d {
  std::string base_url;
  std::string token;
  std::string platform_name;
  std::string platform_details_raw;
  std::string specs_payload;
  std::string perfs_payload;
  std::string specific_circuit_payload;
  std::string architecture_payload;
  bool platform_details_loaded = false;
  PCVL_QDMI_DEVICE_SESSION_STATUS status = PCVL_QDMI_DEVICE_SESSION_STATUS::ALLOCATED;
};

struct PCVL_QDMI_Device_Job_impl_d {
  PCVL_QDMI_Device_Session session = nullptr;
  QDMI_Program_Format format = QDMI_PROGRAM_FORMAT_CUSTOM1;
  QDMI_Job_Status status = QDMI_JOB_STATUS_CREATED;
  std::string job_id;
  std::string program;
  size_t num_shots = 0;
  std::string raw_result_response;
  std::string serialized_results;
};

struct PCVL_QDMI_Site_impl_d {};

struct PCVL_QDMI_Operation_impl_d {};

namespace {

int ensure_platform_details_loaded(PCVL_QDMI_Device_Session session) {
  if (session->platform_details_loaded) {
    return QDMI_SUCCESS;
  }
  if (session->platform_name.empty() || session->base_url.empty()) {
    return QDMI_ERROR_BADSTATE;
  }

  const auto encoded_name = url_encode(session->platform_name);
  if (!encoded_name.has_value()) {
    return QDMI_ERROR_FATAL;
  }

  HttpResponse response;
  auto ok = http_request(
      "GET",
      join_url(session->base_url,
               "/api/platforms/" + *encoded_name + "/processor"),
      session->token, std::nullopt, response);

  if (!ok) {
    return QDMI_ERROR_FATAL;
  }
  if (response.status_code == 401 || response.status_code == 403) {
    return QDMI_ERROR_PERMISSIONDENIED;
  }
  if (response.status_code != 200 ||
      !extract_json_value(response.body, "specs").has_value()) {
    response = {};
    ok = http_request("GET",
                      join_url(session->base_url, "/api/platform/" + *encoded_name),
                      session->token, std::nullopt, response);
    if (!ok) {
      return QDMI_ERROR_FATAL;
    }
    if (response.status_code == 401 || response.status_code == 403) {
      return QDMI_ERROR_PERMISSIONDENIED;
    }
    if (response.status_code != 200) {
      return QDMI_ERROR_FATAL;
    }
  }

  session->platform_details_raw = response.body;
  if (const auto specs = extract_json_value(response.body, "specs"); specs.has_value()) {
    session->specs_payload = *specs;
    if (const auto specific =
            extract_json_value(session->specs_payload, "specific_circuit");
        specific.has_value()) {
      session->specific_circuit_payload = *specific;
    }
    if (const auto architecture =
            extract_json_value(session->specs_payload, "architecture");
        architecture.has_value()) {
      session->architecture_payload = *architecture;
    }
  }
  if (const auto perfs = extract_json_value(response.body, "perfs"); perfs.has_value()) {
    session->perfs_payload = *perfs;
  }
  if (const auto status = extract_json_string(response.body, "status"); status.has_value()) {
    PCVL_QDMI_set_device_status(map_platform_status(*status));
  }
  session->platform_details_loaded = true;
  return QDMI_SUCCESS;
}

} // namespace

int PCVL_QDMI_device_initialize() {
  if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) {
    return QDMI_ERROR_FATAL;
  }
  PCVL_QDMI_set_device_status(QDMI_DEVICE_STATUS_IDLE);
  return QDMI_SUCCESS;
}

int PCVL_QDMI_device_finalize() {
  curl_global_cleanup();
  PCVL_QDMI_set_device_status(QDMI_DEVICE_STATUS_OFFLINE);
  return QDMI_SUCCESS;
}

int PCVL_QDMI_device_session_alloc(PCVL_QDMI_Device_Session *session) {
  if (session == nullptr) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  *session = new (std::nothrow) PCVL_QDMI_Device_Session_impl_d;
  return *session == nullptr ? QDMI_ERROR_OUTOFMEM : QDMI_SUCCESS;
}

int PCVL_QDMI_device_session_init(PCVL_QDMI_Device_Session session) {
  if (session == nullptr) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  if (session->status != PCVL_QDMI_DEVICE_SESSION_STATUS::ALLOCATED) {
    return QDMI_ERROR_BADSTATE;
  }
  if (session->token.empty()) {
    return QDMI_ERROR_PERMISSIONDENIED;
  }
  session->status = PCVL_QDMI_DEVICE_SESSION_STATUS::INITIALIZED;
  return QDMI_SUCCESS;
}

void PCVL_QDMI_device_session_free(PCVL_QDMI_Device_Session session) { delete session; }

int PCVL_QDMI_device_session_set_parameter(PCVL_QDMI_Device_Session session,
                                         QDMI_Device_Session_Parameter param,
                                         const size_t size, const void *value) {
  if (session == nullptr || (value != nullptr && size == 0) ||
      (param >= QDMI_DEVICE_SESSION_PARAMETER_MAX &&
       param != QDMI_DEVICE_SESSION_PARAMETER_CUSTOM1 &&
       param != QDMI_DEVICE_SESSION_PARAMETER_CUSTOM2 &&
       param != QDMI_DEVICE_SESSION_PARAMETER_CUSTOM3 &&
       param != QDMI_DEVICE_SESSION_PARAMETER_CUSTOM4 &&
       param != QDMI_DEVICE_SESSION_PARAMETER_CUSTOM5)) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  if (session->status != PCVL_QDMI_DEVICE_SESSION_STATUS::ALLOCATED) {
    return QDMI_ERROR_BADSTATE;
  }
  if (value == nullptr) {
    return (param == QDMI_DEVICE_SESSION_PARAMETER_BASEURL ||
            param == QDMI_DEVICE_SESSION_PARAMETER_TOKEN ||
            param == QDMI_DEVICE_SESSION_PARAMETER_CUSTOM1)
               ? QDMI_SUCCESS
               : QDMI_ERROR_NOTSUPPORTED;
  }

  const auto as_string = to_parameter_string(size, value);
  switch (param) {
  case QDMI_DEVICE_SESSION_PARAMETER_BASEURL:
    session->base_url = as_string;
    return QDMI_SUCCESS;
  case QDMI_DEVICE_SESSION_PARAMETER_TOKEN:
    session->token = as_string;
    return QDMI_SUCCESS;
  case QDMI_DEVICE_SESSION_PARAMETER_CUSTOM1:
    session->platform_name = as_string;
    return QDMI_SUCCESS;
  default:
    return QDMI_ERROR_NOTSUPPORTED;
  }
}

int PCVL_QDMI_device_session_create_device_job(PCVL_QDMI_Device_Session session,
                                             PCVL_QDMI_Device_Job *job) {
  if (session == nullptr || job == nullptr) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  if (session->status != PCVL_QDMI_DEVICE_SESSION_STATUS::INITIALIZED) {
    return QDMI_ERROR_BADSTATE;
  }
  *job = new (std::nothrow) PCVL_QDMI_Device_Job_impl_d;
  if (*job == nullptr) {
    return QDMI_ERROR_OUTOFMEM;
  }
  (*job)->session = session;
  (*job)->status = QDMI_JOB_STATUS_CREATED;
  (*job)->format = QDMI_PROGRAM_FORMAT_CUSTOM1;

  return QDMI_SUCCESS;
}

void PCVL_QDMI_device_job_free(PCVL_QDMI_Device_Job job) { delete job; }

int PCVL_QDMI_device_job_set_parameter(PCVL_QDMI_Device_Job job,
                                     const QDMI_Device_Job_Parameter param,
                                     const size_t size, const void *value) {
  if (job == nullptr || (value != nullptr && size == 0) ||
      (param >= QDMI_DEVICE_JOB_PARAMETER_MAX &&
       param != QDMI_DEVICE_JOB_PARAMETER_CUSTOM1 &&
       param != QDMI_DEVICE_JOB_PARAMETER_CUSTOM2 &&
       param != QDMI_DEVICE_JOB_PARAMETER_CUSTOM3 &&
       param != QDMI_DEVICE_JOB_PARAMETER_CUSTOM4 &&
       param != QDMI_DEVICE_JOB_PARAMETER_CUSTOM5)) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  if (job->status != QDMI_JOB_STATUS_CREATED) {
    return QDMI_ERROR_BADSTATE;
  }
  if (value == nullptr) {
    return (param == QDMI_DEVICE_JOB_PARAMETER_PROGRAMFORMAT ||
            param == QDMI_DEVICE_JOB_PARAMETER_PROGRAM ||
            param == QDMI_DEVICE_JOB_PARAMETER_SHOTSNUM)
               ? QDMI_SUCCESS
               : QDMI_ERROR_NOTSUPPORTED;
  }

  switch (param) {
  case QDMI_DEVICE_JOB_PARAMETER_PROGRAMFORMAT: {
    const auto format = *static_cast<const QDMI_Program_Format *>(value);
    if (format != QDMI_PROGRAM_FORMAT_CUSTOM1) {
      return QDMI_ERROR_NOTSUPPORTED;
    }
    job->format = format;
    return QDMI_SUCCESS;
  }
  case QDMI_DEVICE_JOB_PARAMETER_PROGRAM:
    job->program.assign(static_cast<const char *>(value), size);
    return QDMI_SUCCESS;
  case QDMI_DEVICE_JOB_PARAMETER_SHOTSNUM:
    job->num_shots = *static_cast<const size_t *>(value);
    return QDMI_SUCCESS;
  default:
    return QDMI_ERROR_NOTSUPPORTED;
  }
}

int PCVL_QDMI_device_job_query_property(PCVL_QDMI_Device_Job job,
                                      const QDMI_Device_Job_Property prop,
                                      const size_t size, void *value,
                                      size_t *size_ret) {
  if (job == nullptr || (value != nullptr && size == 0) ||
      (prop >= QDMI_DEVICE_JOB_PROPERTY_MAX &&
       prop != QDMI_DEVICE_JOB_PROPERTY_CUSTOM1 &&
       prop != QDMI_DEVICE_JOB_PROPERTY_CUSTOM2 &&
       prop != QDMI_DEVICE_JOB_PROPERTY_CUSTOM3 &&
       prop != QDMI_DEVICE_JOB_PROPERTY_CUSTOM4 &&
       prop != QDMI_DEVICE_JOB_PROPERTY_CUSTOM5)) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }

  switch (prop) {
  case QDMI_DEVICE_JOB_PROPERTY_ID:
    return copy_string_result(job->job_id, size, value, size_ret);
  case QDMI_DEVICE_JOB_PROPERTY_PROGRAMFORMAT:
    if (size_ret != nullptr) {
      *size_ret = sizeof(QDMI_Program_Format);
    }
    if (value == nullptr) {
      return QDMI_SUCCESS;
    }
    if (size < sizeof(QDMI_Program_Format)) {
      return QDMI_ERROR_INVALIDARGUMENT;
    }
    *static_cast<QDMI_Program_Format *>(value) = job->format;
    return QDMI_SUCCESS;
  case QDMI_DEVICE_JOB_PROPERTY_PROGRAM:
    if (size_ret != nullptr) {
      *size_ret = job->program.size();
    }
    if (value == nullptr) {
      return QDMI_SUCCESS;
    }
    if (size < job->program.size()) {
      return QDMI_ERROR_INVALIDARGUMENT;
    }
    std::memcpy(value, job->program.data(), job->program.size());
    return QDMI_SUCCESS;
  case QDMI_DEVICE_JOB_PROPERTY_SHOTSNUM:
    if (size_ret != nullptr) {
      *size_ret = sizeof(size_t);
    }
    if (value == nullptr) {
      return QDMI_SUCCESS;
    }
    if (size < sizeof(size_t)) {
      return QDMI_ERROR_INVALIDARGUMENT;
    }
    *static_cast<size_t *>(value) = job->num_shots;
    return QDMI_SUCCESS;
  default:
    return QDMI_ERROR_NOTSUPPORTED;
  }
}

int PCVL_QDMI_device_job_submit(PCVL_QDMI_Device_Job job) {
  if (job == nullptr) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  if (job->status != QDMI_JOB_STATUS_CREATED || job->session == nullptr) {
    return QDMI_ERROR_BADSTATE;
  }
  if (job->format != QDMI_PROGRAM_FORMAT_CUSTOM1 || job->program.empty() ||
      job->session->base_url.empty()) {
    return QDMI_ERROR_BADSTATE;
  }

  HttpResponse response;
  const auto ok = http_request("POST", join_url(job->session->base_url, "/api/job"),
                               job->session->token, job->program, response);
  if (!ok) {
    return QDMI_ERROR_FATAL;
  }
  if (response.status_code == 401 || response.status_code == 403) {
    return QDMI_ERROR_PERMISSIONDENIED;
  }
  if (response.status_code != 200) {
    std::cerr << "Error submitting job: " << response.status_code << " " << response.body << std::endl;
    return QDMI_ERROR_FATAL;
  }

  const auto job_id = extract_json_string(response.body, "job_id");
  if (!job_id.has_value()) {
    return QDMI_ERROR_FATAL;
  }

  job->job_id = *job_id;
  job->status = QDMI_JOB_STATUS_SUBMITTED;
  PCVL_QDMI_set_device_status(QDMI_DEVICE_STATUS_BUSY);
  return QDMI_SUCCESS;
}

int PCVL_QDMI_device_job_cancel(PCVL_QDMI_Device_Job job) {
  if (job == nullptr) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  if (job->job_id.empty() || job->session == nullptr || job->session->base_url.empty()) {
    return QDMI_ERROR_BADSTATE;
  }

  HttpResponse response;
  const auto ok = http_request(
      "POST", join_url(job->session->base_url, "/api/job/cancel/" + job->job_id),
      job->session->token, std::nullopt, response);
  if (!ok) {
    return QDMI_ERROR_FATAL;
  }
  if (response.status_code == 401 || response.status_code == 403) {
    return QDMI_ERROR_PERMISSIONDENIED;
  }
  if (response.status_code != 200) {
    return QDMI_ERROR_FATAL;
  }

  job->status = QDMI_JOB_STATUS_CANCELED;
  PCVL_QDMI_set_device_status(QDMI_DEVICE_STATUS_IDLE);
  return QDMI_SUCCESS;
}

int PCVL_QDMI_device_job_check(PCVL_QDMI_Device_Job job, QDMI_Job_Status *status) {
  if (job == nullptr || status == nullptr) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  if (job->job_id.empty() || job->session == nullptr || job->session->base_url.empty()) {
    return QDMI_ERROR_BADSTATE;
  }

  HttpResponse response;
  const auto ok = http_request(
      "GET", join_url(job->session->base_url, "/api/job/status/" + job->job_id),
      job->session->token, std::nullopt, response);
  if (!ok) {
    return QDMI_ERROR_FATAL;
  }
  if (response.status_code == 401 || response.status_code == 403) {
    return QDMI_ERROR_PERMISSIONDENIED;
  }
  if (response.status_code != 200) {
    return QDMI_ERROR_FATAL;
  }

  const auto remote_status = extract_json_string(response.body, "status");
  if (!remote_status.has_value()) {
    return QDMI_ERROR_FATAL;
  }
  job->status = map_perceval_job_status(*remote_status);
  if (job->status == QDMI_JOB_STATUS_DONE || job->status == QDMI_JOB_STATUS_FAILED ||
      job->status == QDMI_JOB_STATUS_CANCELED) {
    PCVL_QDMI_set_device_status(QDMI_DEVICE_STATUS_IDLE);
  }
  *status = job->status;
  return QDMI_SUCCESS;
}

int PCVL_QDMI_device_job_wait(PCVL_QDMI_Device_Job job, const size_t timeout) {
  if (job == nullptr) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }

  const auto deadline = time(nullptr) + static_cast<time_t>(timeout);
  while (true) {
    QDMI_Job_Status status = QDMI_JOB_STATUS_CREATED;
    const auto rc = PCVL_QDMI_device_job_check(job, &status);
    if (rc != QDMI_SUCCESS) {
      return rc;
    }
    if (status == QDMI_JOB_STATUS_DONE || status == QDMI_JOB_STATUS_FAILED ||
        status == QDMI_JOB_STATUS_CANCELED) {
      return QDMI_SUCCESS;
    }
    if (timeout > 0 && time(nullptr) >= deadline) {
      return QDMI_ERROR_TIMEOUT;
    }
    std::this_thread::sleep_for(std::chrono::seconds(1));
  }
}

int PCVL_QDMI_device_job_get_results(PCVL_QDMI_Device_Job job,
                                   QDMI_Job_Result result, const size_t size,
                                   void *data, size_t *size_ret) {
  if (job == nullptr || (data != nullptr && size == 0) ||
      (result >= QDMI_JOB_RESULT_MAX && result != QDMI_JOB_RESULT_CUSTOM1 &&
       result != QDMI_JOB_RESULT_CUSTOM2 && result != QDMI_JOB_RESULT_CUSTOM3 &&
       result != QDMI_JOB_RESULT_CUSTOM4 && result != QDMI_JOB_RESULT_CUSTOM5)) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  if (job->status != QDMI_JOB_STATUS_DONE) {
    return QDMI_ERROR_BADSTATE;
  }
  if (job->session == nullptr || job->session->base_url.empty()) {
    return QDMI_ERROR_BADSTATE;
  }

  if (job->raw_result_response.empty()) {
    HttpResponse response;
    const auto ok = http_request(
        "GET", join_url(job->session->base_url, "/api/job/result/" + job->job_id),
        job->session->token, std::nullopt, response);
    if (!ok) {
      return QDMI_ERROR_FATAL;
    }
    if (response.status_code == 401 || response.status_code == 403) {
      return QDMI_ERROR_PERMISSIONDENIED;
    }
    if (response.status_code != 200) {
      return QDMI_ERROR_FATAL;
    }
    job->raw_result_response = std::move(response.body);
    const auto extracted = extract_json_string(job->raw_result_response, "results");
    if (extracted.has_value()) {
      job->serialized_results = *extracted;
    }
  }

  switch (result) {
  case QDMI_JOB_RESULT_CUSTOM1:
    return copy_string_result(job->raw_result_response, size, data, size_ret);
  case QDMI_JOB_RESULT_CUSTOM2:
    return copy_string_result(job->serialized_results, size, data, size_ret);
  default:
    return QDMI_ERROR_NOTSUPPORTED;
  }
}

int PCVL_QDMI_device_session_query_device_property(PCVL_QDMI_Device_Session session,
                                                 const QDMI_Device_Property prop,
                                                 const size_t size, void *value,
                                                 size_t *size_ret) {
  if (session == nullptr || (value != nullptr && size == 0) ||
      (prop >= QDMI_DEVICE_PROPERTY_MAX &&
       prop != QDMI_DEVICE_PROPERTY_CUSTOM1 &&
       prop != QDMI_DEVICE_PROPERTY_CUSTOM2 &&
       prop != QDMI_DEVICE_PROPERTY_CUSTOM3 &&
       prop != QDMI_DEVICE_PROPERTY_CUSTOM4 &&
       prop != QDMI_DEVICE_PROPERTY_CUSTOM5)) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  if (session->status != PCVL_QDMI_DEVICE_SESSION_STATUS::INITIALIZED) {
    return QDMI_ERROR_BADSTATE;
  }

  if (prop == QDMI_DEVICE_PROPERTY_NAME) {
    return copy_string_result(session->platform_name.empty() ? "Perceval RPC device"
                                                             : session->platform_name,
                              size, value, size_ret);
  }
  if (prop == QDMI_DEVICE_PROPERTY_VERSION) {
    return copy_string_result(PCVL_QDMI_DEVICE_VERSION, size, value, size_ret);
  }
  if (prop == QDMI_DEVICE_PROPERTY_LIBRARYVERSION) {
    return copy_string_result(QDMI_VERSION, size, value, size_ret);
  }
  if (prop == QDMI_DEVICE_PROPERTY_STATUS) {
    if (const auto rc = ensure_platform_details_loaded(session);
        rc != QDMI_SUCCESS && rc != QDMI_ERROR_BADSTATE) {
      return rc;
    }
    if (size_ret != nullptr) {
      *size_ret = sizeof(QDMI_Device_Status);
    }
    if (value == nullptr) {
      return QDMI_SUCCESS;
    }
    if (size < sizeof(QDMI_Device_Status)) {
      return QDMI_ERROR_INVALIDARGUMENT;
    }
    *static_cast<QDMI_Device_Status *>(value) = PCVL_QDMI_get_device_state()->status;
    return QDMI_SUCCESS;
  }
  if (prop == QDMI_DEVICE_PROPERTY_SUPPORTEDPROGRAMFORMATS) {
    if (size_ret != nullptr) {
      *size_ret = SUPPORTED_PROGRAM_FORMATS.size() * sizeof(QDMI_Program_Format);
    }
    if (value == nullptr) {
      return QDMI_SUCCESS;
    }
    if (size < SUPPORTED_PROGRAM_FORMATS.size() * sizeof(QDMI_Program_Format)) {
      return QDMI_ERROR_INVALIDARGUMENT;
    }
    std::memcpy(value, SUPPORTED_PROGRAM_FORMATS.data(),
                SUPPORTED_PROGRAM_FORMATS.size() * sizeof(QDMI_Program_Format));
    return QDMI_SUCCESS;
  }

  const auto rc = ensure_platform_details_loaded(session);
  if (rc != QDMI_SUCCESS) {
    return rc;
  }
  switch (prop) {
  case QDMI_DEVICE_PROPERTY_CUSTOM1:
    return copy_string_result(session->specs_payload, size, value, size_ret);
  case QDMI_DEVICE_PROPERTY_CUSTOM2:
    return copy_string_result(session->perfs_payload, size, value, size_ret);
  case QDMI_DEVICE_PROPERTY_CUSTOM3:
    return copy_string_result(session->platform_details_raw, size, value, size_ret);
  case QDMI_DEVICE_PROPERTY_CUSTOM4:
    return copy_string_result(session->specific_circuit_payload, size, value,
                              size_ret);
  case QDMI_DEVICE_PROPERTY_CUSTOM5:
    return copy_string_result(session->architecture_payload, size, value, size_ret);
  default:
    return QDMI_ERROR_NOTSUPPORTED;
  }
}

int PCVL_QDMI_device_session_query_site_property(PCVL_QDMI_Device_Session session,
                                               PCVL_QDMI_Site site,
                                               const QDMI_Site_Property prop,
                                               const size_t size, void *value,
                                               size_t *size_ret) {
  static_cast<void>(session);
  static_cast<void>(site);
  static_cast<void>(prop);
  static_cast<void>(size);
  static_cast<void>(value);
  static_cast<void>(size_ret);
  return QDMI_ERROR_NOTSUPPORTED;
}

int PCVL_QDMI_device_session_query_operation_property(
    PCVL_QDMI_Device_Session session, PCVL_QDMI_Operation operation,
    const size_t num_sites, const PCVL_QDMI_Site *sites, const size_t num_params,
    const double *params, const QDMI_Operation_Property prop, const size_t size,
    void *value, size_t *size_ret) {
  static_cast<void>(session);
  static_cast<void>(operation);
  static_cast<void>(num_sites);
  static_cast<void>(sites);
  static_cast<void>(num_params);
  static_cast<void>(params);
  static_cast<void>(prop);
  static_cast<void>(size);
  static_cast<void>(value);
  static_cast<void>(size_ret);
  return QDMI_ERROR_NOTSUPPORTED;
}

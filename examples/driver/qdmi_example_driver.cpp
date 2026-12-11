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

#include "qdmi_example_driver.h"

#include "qdmi/client.h"
#include "qdmi/device.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <memory>
#include <new>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace {
constexpr size_t MAX_PROFILE_BYTES = 16 * 1024 * 1024;
enum class SessionStatus : unsigned char { Allocated, Initialized };

struct DeviceConfig {
  std::string library;
  std::string prefix;
  std::string id;
  std::optional<std::string> base_url;
  std::optional<std::string> platform;
  std::optional<std::string> profile;
};
} // namespace

struct QDMI_Library {
  void *handle = nullptr;
  bool initialized = false;
  DeviceConfig config;

  decltype(QDMI_device_initialize) *device_initialize{};
  decltype(QDMI_device_finalize) *device_finalize{};
  decltype(QDMI_device_session_alloc) *device_session_alloc{};
  decltype(QDMI_device_session_init) *device_session_init{};
  decltype(QDMI_device_session_free) *device_session_free{};
  decltype(QDMI_device_session_set_parameter) *device_session_set_parameter{};
  decltype(QDMI_device_session_create_device_job)
      *device_session_create_device_job{};
  decltype(QDMI_device_session_retrieve_device_job_by_id)
      *device_session_retrieve_device_job_by_id{};
  decltype(QDMI_device_job_free) *device_job_free{};
  decltype(QDMI_device_job_set_parameter) *device_job_set_parameter{};
  decltype(QDMI_device_job_set_programs) *device_job_set_programs{};
  decltype(QDMI_device_job_get_program) *device_job_get_program{};
  decltype(QDMI_device_job_get_program_status) *device_job_get_program_status{};
  decltype(QDMI_device_job_query_property) *device_job_query_property{};
  decltype(QDMI_device_job_submit) *device_job_submit{};
  decltype(QDMI_device_job_cancel) *device_job_cancel{};
  decltype(QDMI_device_job_check) *device_job_check{};
  decltype(QDMI_device_job_wait) *device_job_wait{};
  decltype(QDMI_device_job_get_results) *device_job_get_results{};
  decltype(QDMI_device_session_query_device_property)
      *device_session_query_device_property{};
  decltype(QDMI_device_session_query_site_property)
      *device_session_query_site_property{};
  decltype(QDMI_device_session_query_operation_property)
      *device_session_query_operation_property{};

  QDMI_Library() = default;
  QDMI_Library(const QDMI_Library &) = delete;
  QDMI_Library &operator=(const QDMI_Library &) = delete;
  QDMI_Library(QDMI_Library &&) = delete;
  QDMI_Library &operator=(QDMI_Library &&) = delete;

  int close() noexcept {
    int rc = QDMI_SUCCESS;
    if (initialized) {
      initialized = false;
      try {
        rc = device_finalize();
      } catch (const std::bad_alloc &) {
        rc = QDMI_ERROR_OUTOFMEM;
      } catch (...) {
        rc = QDMI_ERROR_FATAL;
      }
    }
    if (handle != nullptr) {
      auto *previous = std::exchange(handle, nullptr);
      if (dlclose(previous) != 0 && rc == QDMI_SUCCESS) {
        rc = QDMI_ERROR_FATAL;
      }
    }
    return rc;
  }

  ~QDMI_Library() { (void)close(); }
};

struct QDMI_Device_impl_d {
  QDMI_Library *library = nullptr;
  QDMI_Session session = nullptr;
  QDMI_Device_Session device_session = nullptr;

  ~QDMI_Device_impl_d() {
    if (device_session != nullptr) {
      try {
        library->device_session_free(device_session);
      } catch (...) {
        // Cleanup must continue for the other devices and libraries.
      }
    }
  }
};

struct QDMI_Session_impl_d {
  SessionStatus status = SessionStatus::Allocated;
  std::vector<std::unique_ptr<QDMI_Device_impl_d>> devices;
  std::optional<std::string> token;
  std::optional<std::string> base_url;
  std::optional<std::string> platform;
  std::optional<std::string> profile;
  bool readwrite = false;
  std::unordered_set<QDMI_Job> jobs;
};

struct QDMI_Job_impl_d {
  QDMI_Device device = nullptr;
  QDMI_Device_Job device_job = nullptr;

  ~QDMI_Job_impl_d() {
    if (device_job != nullptr) {
      try {
        device->library->device_job_free(device_job);
      } catch (...) {
        // No exception from a device may escape a C ABI cleanup function.
      }
    }
  }
};

namespace {

struct DriverState {
  bool initialized = false;
  // Destruction order also keeps sessions/jobs ahead of their loaded libraries.
  std::vector<std::unique_ptr<QDMI_Library>> libraries;
  std::unordered_map<QDMI_Session, std::unique_ptr<QDMI_Session_impl_d>>
      sessions;
  std::unordered_map<QDMI_Job, std::unique_ptr<QDMI_Job_impl_d>> jobs;
};

DriverState &state() {
  static DriverState driver;
  return driver;
}

template <class Enum>
bool valid_enum(Enum value, Enum maximum, Enum first_custom, Enum last_custom) {
  const auto raw = static_cast<std::int64_t>(value);
  return (raw >= 0 && raw < static_cast<std::int64_t>(maximum)) ||
         (raw >= static_cast<std::int64_t>(first_custom) &&
          raw <= static_cast<std::int64_t>(last_custom));
}

bool known_session(QDMI_Session session) {
  return session != nullptr && state().sessions.contains(session);
}

bool known_job(QDMI_Job job) {
  return job != nullptr && state().jobs.contains(job);
}

bool known_device(QDMI_Device device) {
  if (device == nullptr) {
    return false;
  }
  for (const auto &[handle, session] : state().sessions) {
    (void)handle;
    if (std::ranges::any_of(session->devices, [device](const auto &entry) {
          return entry.get() == device;
        })) {
      return true;
    }
  }
  return false;
}

bool valid_prefix(std::string_view prefix) {
  if (prefix.empty() ||
      !(std::isalpha(static_cast<unsigned char>(prefix.front())) != 0 ||
        prefix.front() == '_')) {
    return false;
  }
  return std::ranges::all_of(
      prefix, [](unsigned char c) { return std::isalnum(c) != 0 || c == '_'; });
}

bool parse_tokens(const std::string &line, std::vector<std::string> &tokens) {
  std::istringstream input(line);
  while (true) {
    input >> std::ws;
    if (input.eof() || input.peek() == '#') {
      return true;
    }
    std::string token;
    if (input.peek() == '"') {
      if (!(input >> std::quoted(token))) {
        return false;
      }
      const auto next = input.peek();
      if (next != std::char_traits<char>::eof() && next != '#' &&
          std::isspace(static_cast<unsigned char>(next)) == 0) {
        return false;
      }
    } else {
      while (input.peek() != std::char_traits<char>::eof() &&
             input.peek() != '#' &&
             std::isspace(static_cast<unsigned char>(input.peek())) == 0) {
        token.push_back(static_cast<char>(input.get()));
      }
    }
    if (token.find('\0') != std::string::npos) {
      return false;
    }
    tokens.push_back(std::move(token));
    if (tokens.size() > 5) {
      return false;
    }
  }
}

bool path_allowed(const std::filesystem::path &path) {
  std::error_code error;
  const auto resolved = std::filesystem::canonical(path, error);
  if (error) {
    return false;
  }
  std::vector<std::filesystem::path> allowed;
  const auto cwd =
      std::filesystem::canonical(std::filesystem::current_path(), error);
  if (!error) {
    allowed.push_back(cwd);
  }
  if (const char *home = std::getenv("HOME"); home != nullptr) {
    const auto directory = std::filesystem::canonical(home, error);
    if (!error) {
      allowed.push_back(directory);
    }
  }
  return std::ranges::any_of(allowed, [&resolved](const auto &directory) {
    return std::mismatch(directory.begin(), directory.end(), resolved.begin(),
                         resolved.end())
               .first == directory.end();
  });
}

std::filesystem::path relative_to(const std::filesystem::path &directory,
                                  const std::string &name) {
  const std::filesystem::path path(name);
  return (path.is_absolute() ? path : directory / path).lexically_normal();
}

int read_profile(const std::filesystem::path &path, std::string &profile) {
  std::ifstream file(path, std::ios::binary);
  if (!file) {
    return QDMI_ERROR_FATAL;
  }
  std::array<char, 4096> chunk{};
  while (file) {
    file.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
    const auto bytes = static_cast<size_t>(file.gcount());
    if (bytes > MAX_PROFILE_BYTES - profile.size()) {
      return QDMI_ERROR_INVALIDARGUMENT;
    }
    profile.append(chunk.data(), bytes);
  }
  return file.eof() ? QDMI_SUCCESS : QDMI_ERROR_FATAL;
}

int read_config(const std::filesystem::path &path,
                std::vector<DeviceConfig> &configs) {
  std::ifstream file(path);
  if (!file) {
    return QDMI_ERROR_FATAL;
  }
  const auto directory = std::filesystem::absolute(path).parent_path();
  std::set<std::pair<std::string, std::string>> seen;
  std::unordered_set<std::string> seen_ids;
  std::string line;
  while (std::getline(file, line)) {
    std::vector<std::string> tokens;
    if (!parse_tokens(line, tokens)) {
      return QDMI_ERROR_INVALIDARGUMENT;
    }
    if (tokens.empty()) {
      continue;
    }
    if (tokens.size() < 2 || tokens[0].empty() || !valid_prefix(tokens[1]) ||
        (tokens.size() >= 4 && tokens[1] != "PCVL") ||
        (tokens.size() == 5 && tokens[4].empty())) {
      return QDMI_ERROR_INVALIDARGUMENT;
    }
    DeviceConfig config;
    const std::filesystem::path library_path(tokens[0]);
    config.library = library_path.has_parent_path()
                         ? relative_to(directory, tokens[0]).string()
                         : tokens[0];
    config.prefix = std::move(tokens[1]);
    config.id = tokens.size() == 3
                    ? std::move(tokens[2])
                    : "device." + std::to_string(configs.size() + 1);
    if (config.id.empty() || !seen_ids.insert(config.id).second ||
        !seen.emplace(config.library, config.prefix).second) {
      return QDMI_ERROR_INVALIDARGUMENT;
    }
    if (tokens.size() >= 4) {
      config.base_url = std::move(tokens[2]);
      config.platform = std::move(tokens[3]);
    }
    if (tokens.size() == 5) {
      std::string profile;
      const auto rc = read_profile(relative_to(directory, tokens[4]), profile);
      if (rc != QDMI_SUCCESS) {
        return rc;
      }
      config.profile = std::move(profile);
    }
    configs.push_back(std::move(config));
  }
  if (!file.eof()) {
    return QDMI_ERROR_FATAL;
  }
  return configs.empty() ? QDMI_ERROR_INVALIDARGUMENT : QDMI_SUCCESS;
}

#define LOAD_SYMBOL(library, symbol)                                           \
  do {                                                                         \
    const auto name = (library).config.prefix + "_QDMI_" + #symbol;            \
    (library).symbol = reinterpret_cast<decltype((library).symbol)>(           \
        dlsym((library).handle, name.c_str()));                                \
    if ((library).symbol == nullptr) {                                         \
      return QDMI_ERROR_FATAL;                                                 \
    }                                                                          \
  } while (false)

int load_library(const DeviceConfig &config,
                 const std::vector<std::unique_ptr<QDMI_Library>> &previous,
                 std::unique_ptr<QDMI_Library> &result) {
  auto library = std::make_unique<QDMI_Library>();
  library->config = config;
  library->handle = dlopen(config.library.c_str(), RTLD_NOW | RTLD_LOCAL);
  if (library->handle == nullptr) {
    return QDMI_ERROR_FATAL;
  }
  if (std::ranges::any_of(previous, [&library](const auto &entry) {
        return entry->handle == library->handle &&
               entry->config.prefix == library->config.prefix;
      })) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  LOAD_SYMBOL(*library, device_initialize);
  LOAD_SYMBOL(*library, device_finalize);
  LOAD_SYMBOL(*library, device_session_alloc);
  LOAD_SYMBOL(*library, device_session_init);
  LOAD_SYMBOL(*library, device_session_free);
  LOAD_SYMBOL(*library, device_session_set_parameter);
  // Resolve the complete 1.4 Device API before making any calls into the DSO.
  // The result getter retains its symbol name but has a different signature.
  LOAD_SYMBOL(*library, device_job_set_programs);
  LOAD_SYMBOL(*library, device_job_get_program);
  LOAD_SYMBOL(*library, device_job_get_program_status);
  LOAD_SYMBOL(*library, device_session_retrieve_device_job_by_id);
  LOAD_SYMBOL(*library, device_session_create_device_job);
  LOAD_SYMBOL(*library, device_job_free);
  LOAD_SYMBOL(*library, device_job_set_parameter);
  LOAD_SYMBOL(*library, device_job_query_property);
  LOAD_SYMBOL(*library, device_job_submit);
  LOAD_SYMBOL(*library, device_job_cancel);
  LOAD_SYMBOL(*library, device_job_check);
  LOAD_SYMBOL(*library, device_job_wait);
  LOAD_SYMBOL(*library, device_job_get_results);
  LOAD_SYMBOL(*library, device_session_query_device_property);
  LOAD_SYMBOL(*library, device_session_query_site_property);
  LOAD_SYMBOL(*library, device_session_query_operation_property);
  const auto rc = library->device_initialize();
  if (rc != QDMI_SUCCESS) {
    return rc;
  }
  library->initialized = true;
  result = std::move(library);
  return QDMI_SUCCESS;
}

#undef LOAD_SYMBOL

int set_string(QDMI_Device_impl_d &device, QDMI_Device_Session_Parameter param,
               const std::string &text) {
  return device.library->device_session_set_parameter(
      device.device_session, param, text.size() + 1, text.c_str());
}

int configure_device(QDMI_Device_impl_d &device,
                     const QDMI_Session_impl_d &session) {
  const auto &config = device.library->config;
  const bool perceval = config.prefix == "PCVL";
  if (!perceval || !session.token->empty()) {
    const auto rc =
        set_string(device, QDMI_DEVICE_SESSION_PARAMETER_TOKEN, *session.token);
    if (rc != QDMI_SUCCESS) {
      return rc;
    }
  }
  if (perceval) {
    const std::array parameters{
        std::pair{QDMI_DEVICE_SESSION_PARAMETER_BASEURL,
                  session.base_url ? &session.base_url : &config.base_url},
        std::pair{QDMI_DEVICE_SESSION_PARAMETER_CUSTOM1,
                  session.platform ? &session.platform : &config.platform},
        std::pair{QDMI_DEVICE_SESSION_PARAMETER_CUSTOM2,
                  session.profile ? &session.profile : &config.profile}};
    for (size_t index = 0; index < parameters.size(); ++index) {
      const auto &[param, value] = parameters[index];
      const bool overridden = index == 0   ? session.base_url.has_value()
                              : index == 1 ? session.platform.has_value()
                                           : session.profile.has_value();
      if (!value->has_value() ||
          (index < 2 && !overridden && value->value().empty())) {
        continue;
      }
      const auto rc = set_string(device, param, value->value());
      if (rc != QDMI_SUCCESS) {
        return rc;
      }
    }
  }
  return device.library->device_session_init(device.device_session);
}

int register_job(std::unique_ptr<QDMI_Job_impl_d> allocated, QDMI_Job *job) {
  if (allocated->device_job == nullptr) {
    return QDMI_ERROR_FATAL;
  }
  auto *handle = allocated.get();
  auto &jobs = allocated->device->session->jobs;
  jobs.insert(handle);
  try {
    state().jobs.emplace(handle, std::move(allocated));
  } catch (...) {
    jobs.erase(handle);
    throw;
  }
  *job = handle;
  return QDMI_SUCCESS;
}

void free_job(QDMI_Job job) {
  auto &driver = state();
  const auto found = driver.jobs.find(job);
  if (found == driver.jobs.end()) {
    return;
  }
  found->second->device->session->jobs.erase(job);
  driver.jobs.erase(found);
}

void free_session(QDMI_Session session) {
  auto &driver = state();
  const auto found = driver.sessions.find(session);
  if (found == driver.sessions.end()) {
    return;
  }
  while (!found->second->jobs.empty()) {
    free_job(*found->second->jobs.begin());
  }
  driver.sessions.erase(found);
}

std::optional<std::string> parameter_text(size_t size, const void *value) {
  std::string text(static_cast<const char *>(value), size);
  if (!text.empty() && text.back() == '\0') {
    text.pop_back();
  }
  if (text.find('\0') != std::string::npos) {
    return std::nullopt;
  }
  return text;
}

} // namespace

#define DRIVER_CATCH_ERRORS                                                    \
  catch (const std::bad_alloc &) {                                             \
    return QDMI_ERROR_OUTOFMEM;                                                \
  }                                                                            \
  catch (...) {                                                                \
    return QDMI_ERROR_FATAL;                                                   \
  }

uint32_t QDMI_driver_get_client_abi_version() {
  return QDMI_CLIENT_ABI_VERSION;
}

int QDMI_driver_init() try {
  auto &driver = state();
  if (driver.initialized) {
    return QDMI_ERROR_BADSTATE;
  }
  const auto *configured = std::getenv("QDMI_CONF");
  const std::filesystem::path path =
      configured == nullptr ? "qdmi.conf" : configured;
  if (!path_allowed(path)) {
    return QDMI_ERROR_FATAL;
  }
  std::vector<DeviceConfig> configs;
  const auto config_rc = read_config(path, configs);
  if (config_rc != QDMI_SUCCESS) {
    return config_rc;
  }
  std::vector<std::unique_ptr<QDMI_Library>> libraries;
  for (const auto &config : configs) {
    std::unique_ptr<QDMI_Library> library;
    const auto rc = load_library(config, libraries, library);
    if (rc != QDMI_SUCCESS) {
      return rc;
    }
    libraries.push_back(std::move(library));
  }
  driver.libraries.swap(libraries);
  driver.initialized = true;
  return QDMI_SUCCESS;
}
DRIVER_CATCH_ERRORS

int QDMI_driver_shutdown() try {
  auto &driver = state();
  while (!driver.sessions.empty()) {
    free_session(driver.sessions.begin()->first);
  }
  driver.jobs.clear();
  int rc = QDMI_SUCCESS;
  for (auto it = driver.libraries.rbegin(); it != driver.libraries.rend();
       ++it) {
    const auto close_rc = (*it)->close();
    if (rc == QDMI_SUCCESS && close_rc != QDMI_SUCCESS) {
      rc = close_rc;
    }
  }
  driver.libraries.clear();
  driver.initialized = false;
  return rc;
}
DRIVER_CATCH_ERRORS

int QDMI_session_alloc(QDMI_Session *session) try {
  if (session == nullptr) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  *session = nullptr;
  auto &driver = state();
  if (!driver.initialized) {
    const auto rc = QDMI_driver_init();
    if (rc != QDMI_SUCCESS) {
      return rc;
    }
  }
  auto allocated = std::make_unique<QDMI_Session_impl_d>();
  auto *handle = allocated.get();
  driver.sessions.emplace(handle, std::move(allocated));
  *session = handle;
  return QDMI_SUCCESS;
}
DRIVER_CATCH_ERRORS

int QDMI_session_init(QDMI_Session session) try {
  if (!known_session(session)) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  if (session->status != SessionStatus::Allocated) {
    return QDMI_ERROR_BADSTATE;
  }
  if (!session->token) {
    return QDMI_ERROR_PERMISSIONDENIED;
  }
  std::vector<std::unique_ptr<QDMI_Device_impl_d>> devices;
  for (const auto &library : state().libraries) {
    auto device = std::make_unique<QDMI_Device_impl_d>();
    device->library = library.get();
    device->session = session;
    const auto alloc_rc =
        library->device_session_alloc(&device->device_session);
    if (alloc_rc != QDMI_SUCCESS) {
      return alloc_rc;
    }
    if (device->device_session == nullptr) {
      return QDMI_ERROR_FATAL;
    }
    const auto init_rc = configure_device(*device, *session);
    if (init_rc != QDMI_SUCCESS) {
      return init_rc;
    }
    devices.push_back(std::move(device));
  }
  session->devices.swap(devices);
  session->readwrite = !session->token->empty();
  session->status = SessionStatus::Initialized;
  return QDMI_SUCCESS;
}
DRIVER_CATCH_ERRORS

void QDMI_session_free(QDMI_Session session) {
  try {
    free_session(session);
  } catch (...) {
  }
}

int QDMI_session_set_parameter(QDMI_Session session,
                               QDMI_Session_Parameter param, size_t size,
                               const void *value) try {
  if (!known_session(session) || (value != nullptr && size == 0) ||
      !valid_enum(param, QDMI_SESSION_PARAMETER_MAX,
                  QDMI_SESSION_PARAMETER_CUSTOM1,
                  QDMI_SESSION_PARAMETER_CUSTOM5)) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  if (session->status != SessionStatus::Allocated) {
    return QDMI_ERROR_BADSTATE;
  }
  if (param != QDMI_SESSION_PARAMETER_TOKEN &&
      param != QDMI_SESSION_PARAMETER_CUSTOM1 &&
      param != QDMI_SESSION_PARAMETER_CUSTOM2 &&
      param != QDMI_SESSION_PARAMETER_CUSTOM3) {
    return QDMI_ERROR_NOTSUPPORTED;
  }
  if (value == nullptr) {
    return QDMI_SUCCESS;
  }
  if (param == QDMI_SESSION_PARAMETER_CUSTOM3 && size > MAX_PROFILE_BYTES + 1) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  auto text = parameter_text(size, value);
  if (!text) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  switch (param) {
  case QDMI_SESSION_PARAMETER_TOKEN:
    session->token = std::move(text);
    break;
  case QDMI_SESSION_PARAMETER_CUSTOM1:
    session->base_url = std::move(text);
    break;
  case QDMI_SESSION_PARAMETER_CUSTOM2:
    session->platform = std::move(text);
    break;
  case QDMI_SESSION_PARAMETER_CUSTOM3:
    if (text->size() > MAX_PROFILE_BYTES) {
      return QDMI_ERROR_INVALIDARGUMENT;
    }
    session->profile = std::move(text);
    break;
  default:
    return QDMI_ERROR_NOTSUPPORTED;
  }
  return QDMI_SUCCESS;
}
DRIVER_CATCH_ERRORS

int QDMI_session_query_session_property(QDMI_Session session,
                                        QDMI_Session_Property prop, size_t size,
                                        void *value, size_t *size_ret) try {
  if (!known_session(session) || !valid_enum(prop, QDMI_SESSION_PROPERTY_MAX,
                                             QDMI_SESSION_PROPERTY_CUSTOM1,
                                             QDMI_SESSION_PROPERTY_CUSTOM5)) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  if (session->status != SessionStatus::Initialized) {
    return QDMI_ERROR_BADSTATE;
  }
  if (prop != QDMI_SESSION_PROPERTY_DEVICES) {
    return QDMI_ERROR_NOTSUPPORTED;
  }
  if (session->devices.size() >
      std::numeric_limits<size_t>::max() / sizeof(QDMI_Device)) {
    return QDMI_ERROR_FATAL;
  }
  const auto bytes = session->devices.size() * sizeof(QDMI_Device);
  if (size_ret != nullptr) {
    *size_ret = bytes;
  }
  if (value != nullptr) {
    if (size < bytes) {
      return QDMI_ERROR_INVALIDARGUMENT;
    }
    for (size_t index = 0; index < session->devices.size(); ++index) {
      const auto handle = session->devices[index].get();
      std::memcpy(static_cast<char *>(value) + index * sizeof(QDMI_Device),
                  &handle, sizeof(handle));
    }
  }
  return QDMI_SUCCESS;
}
DRIVER_CATCH_ERRORS

int QDMI_device_create_job(QDMI_Device device, QDMI_Job *job) try {
  if (job != nullptr) {
    *job = nullptr;
  }
  if (!known_device(device) || job == nullptr) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  if (!device->session->readwrite) {
    return QDMI_ERROR_PERMISSIONDENIED;
  }
  auto allocated = std::make_unique<QDMI_Job_impl_d>();
  allocated->device = device;
  const auto rc = device->library->device_session_create_device_job(
      device->device_session, &allocated->device_job);
  if (rc != QDMI_SUCCESS) {
    return rc;
  }
  return register_job(std::move(allocated), job);
}
DRIVER_CATCH_ERRORS

int QDMI_session_retrieve_job_by_id(QDMI_Device device, const char *job_id,
                                    QDMI_Job *job) try {
  if (job != nullptr) {
    *job = nullptr;
  }
  if (!known_device(device) || job_id == nullptr || *job_id == '\0' ||
      job == nullptr) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  if (!device->session->readwrite) {
    return QDMI_ERROR_PERMISSIONDENIED;
  }
  auto retrieved = std::make_unique<QDMI_Job_impl_d>();
  retrieved->device = device;
  const auto rc = device->library->device_session_retrieve_device_job_by_id(
      device->device_session, job_id, &retrieved->device_job);
  if (rc != QDMI_SUCCESS) {
    return rc;
  }
  return register_job(std::move(retrieved), job);
}
DRIVER_CATCH_ERRORS

void QDMI_job_free(QDMI_Job job) {
  try {
    free_job(job);
  } catch (...) {
  }
}

int QDMI_job_set_parameter(QDMI_Job job, QDMI_Job_Parameter param, size_t size,
                           const void *value) try {
  if (!known_job(job) || (value != nullptr && size == 0) ||
      !valid_enum(param, QDMI_JOB_PARAMETER_MAX, QDMI_JOB_PARAMETER_CUSTOM1,
                  QDMI_JOB_PARAMETER_CUSTOM5)) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  if (value != nullptr && param == QDMI_JOB_PARAMETER_SHOTSNUM &&
      size != sizeof(size_t)) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  return job->device->library->device_job_set_parameter(
      job->device_job, static_cast<QDMI_Device_Job_Parameter>(param), size,
      value);
}
DRIVER_CATCH_ERRORS

int QDMI_job_set_programs(QDMI_Job job, QDMI_Program_Format format, size_t count,
                          const size_t *sizes,
                          const void *const *programs) try {
  if (!known_job(job)) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  return job->device->library->device_job_set_programs(
      job->device_job, format, count, sizes, programs);
}
DRIVER_CATCH_ERRORS

int QDMI_job_get_program(QDMI_Job job, size_t program_index, size_t size,
                         void *data, size_t *size_ret) try {
  if (!known_job(job)) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  return job->device->library->device_job_get_program(
      job->device_job, program_index, size, data, size_ret);
}
DRIVER_CATCH_ERRORS

int QDMI_job_get_program_status(QDMI_Job job, size_t program_index,
                                QDMI_Job_Status *status) try {
  if (!known_job(job) || status == nullptr) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  return job->device->library->device_job_get_program_status(
      job->device_job, program_index, status);
}
DRIVER_CATCH_ERRORS

int QDMI_job_query_property(QDMI_Job job, QDMI_Job_Property prop, size_t size,
                            void *value, size_t *size_ret) try {
  if (!known_job(job) ||
      !valid_enum(prop, QDMI_JOB_PROPERTY_MAX, QDMI_JOB_PROPERTY_CUSTOM1,
                  QDMI_JOB_PROPERTY_CUSTOM5)) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  return job->device->library->device_job_query_property(
      job->device_job, static_cast<QDMI_Device_Job_Property>(prop), size, value,
      size_ret);
}
DRIVER_CATCH_ERRORS

int QDMI_job_submit(QDMI_Job job) try {
  if (!known_job(job)) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  return job->device->library->device_job_submit(job->device_job);
}
DRIVER_CATCH_ERRORS

int QDMI_job_cancel(QDMI_Job job) try {
  if (!known_job(job)) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  return job->device->library->device_job_cancel(job->device_job);
}
DRIVER_CATCH_ERRORS

int QDMI_job_check(QDMI_Job job, QDMI_Job_Status *status) try {
  if (!known_job(job) || status == nullptr) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  return job->device->library->device_job_check(job->device_job, status);
}
DRIVER_CATCH_ERRORS

int QDMI_job_wait(QDMI_Job job, size_t timeout) try {
  if (!known_job(job)) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  return job->device->library->device_job_wait(job->device_job, timeout);
}
DRIVER_CATCH_ERRORS

int QDMI_job_get_results(QDMI_Job job, size_t program_index,
                         QDMI_Job_Result result, size_t size, void *data,
                         size_t *size_ret) try {
  if (!known_job(job) ||
      !valid_enum(result, QDMI_JOB_RESULT_MAX, QDMI_JOB_RESULT_CUSTOM1,
                  QDMI_JOB_RESULT_CUSTOM5)) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  return job->device->library->device_job_get_results(
      job->device_job, program_index, result, size, data, size_ret);
}
DRIVER_CATCH_ERRORS

int QDMI_device_query_device_property(QDMI_Device device,
                                      QDMI_Device_Property prop, size_t size,
                                      void *value, size_t *size_ret) try {
  if (!known_device(device) ||
      !valid_enum(prop, QDMI_DEVICE_PROPERTY_MAX, QDMI_DEVICE_PROPERTY_CUSTOM1,
                  QDMI_DEVICE_PROPERTY_CUSTOM5)) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  if (prop == QDMI_DEVICE_PROPERTY_ID) {
    const auto &id = device->library->config.id;
    const auto bytes = id.size() + 1;
    if (size_ret != nullptr) {
      *size_ret = bytes;
    }
    if (value != nullptr) {
      if (size < bytes) {
        return QDMI_ERROR_INVALIDARGUMENT;
      }
      std::memcpy(value, id.c_str(), bytes);
    }
    return QDMI_SUCCESS;
  }
  return device->library->device_session_query_device_property(
      device->device_session, prop, size, value, size_ret);
}
DRIVER_CATCH_ERRORS

int QDMI_device_query_site_property(QDMI_Device device, QDMI_Site site,
                                    QDMI_Site_Property prop, size_t size,
                                    void *value, size_t *size_ret) try {
  if (!known_device(device) || site == nullptr ||
      !valid_enum(prop, QDMI_SITE_PROPERTY_MAX, QDMI_SITE_PROPERTY_CUSTOM1,
                  QDMI_SITE_PROPERTY_CUSTOM5)) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  return device->library->device_session_query_site_property(
      device->device_session, site, prop, size, value, size_ret);
}
DRIVER_CATCH_ERRORS

int QDMI_device_query_operation_property(
    QDMI_Device device, QDMI_Operation operation, size_t num_sites,
    const QDMI_Site *sites, size_t num_params, const double *params,
    QDMI_Operation_Property prop, size_t size, void *value,
    size_t *size_ret) try {
  if (!known_device(device) || operation == nullptr ||
      !valid_enum(prop, QDMI_OPERATION_PROPERTY_MAX,
                  QDMI_OPERATION_PROPERTY_CUSTOM1,
                  QDMI_OPERATION_PROPERTY_CUSTOM5)) {
    return QDMI_ERROR_INVALIDARGUMENT;
  }
  return device->library->device_session_query_operation_property(
      device->device_session, operation, num_sites, sites, num_params, params,
      prop, size, value, size_ret);
}
DRIVER_CATCH_ERRORS

#undef DRIVER_CATCH_ERRORS

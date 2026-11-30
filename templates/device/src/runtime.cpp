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

#include "runtime.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdlib>
#include <curl/curl.h>
#include <fstream>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

namespace pcvl {
namespace {

class CurlGlobal {
public:
  CurlGlobal() {
    if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) {
      throw std::runtime_error("Could not initialize the HTTP runtime");
    }
  }
  ~CurlGlobal() { curl_global_cleanup(); }
  CurlGlobal(const CurlGlobal &) = delete;
  CurlGlobal &operator=(const CurlGlobal &) = delete;
  CurlGlobal(CurlGlobal &&) = delete;
  CurlGlobal &operator=(CurlGlobal &&) = delete;
};

std::shared_ptr<CurlGlobal> curl_global() {
  // The static owner keeps curl initialized until process shutdown. Each
  // runtime also owns a reference, so static destruction cannot invalidate a
  // still-live session's transport.
  static const auto instance = std::make_shared<CurlGlobal>();
  return instance;
}

size_t receive_body(char *data, size_t size, size_t count,
                    void *userdata) noexcept {
  if (size != 0 && count > std::numeric_limits<size_t>::max() / size) {
    return 0;
  }
  const auto byte_count = size * count;
  try {
    static_cast<std::string *>(userdata)->append(data, byte_count);
    return byte_count;
  } catch (...) {
    // A C callback must never let an allocation exception cross libcurl.
    return 0;
  }
}

bool restrict_http_protocols(CURL *handle) {
#if LIBCURL_VERSION_NUM >= 0x075500
  // New SDK headers can be used while the deployed system still provides an
  // older libcurl (notably macOS 11). Check the loaded library, not just
  // headers. https://curl.se/libcurl/c/CURLOPT_PROTOCOLS_STR.html
  const auto *version = curl_version_info(CURLVERSION_NOW);
  if (version != nullptr && version->version_num >= 0x075500) {
    const auto rc =
        curl_easy_setopt(handle, CURLOPT_PROTOCOLS_STR, "http,https");
    if (rc != CURLE_UNKNOWN_OPTION) {
      return rc == CURLE_OK;
    }
  }
#endif

  // The legacy bitmask can represent this complete allowlist and exists in
  // every supported libcurl >= 7.62. Suppress only this deliberate fallback.
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#elif defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4996)
#endif
  const auto rc =
      curl_easy_setopt(handle, CURLOPT_PROTOCOLS,
                       static_cast<long>(CURLPROTO_HTTP | CURLPROTO_HTTPS));
#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#elif defined(_MSC_VER)
#pragma warning(pop)
#endif
  return rc == CURLE_OK;
}

template <class IsReadable>
std::optional<std::string_view> select_ca_bundle(std::string_view explicit_path,
                                                 IsReadable is_readable) {
  if (!explicit_path.empty()) {
    // Do not replace an explicit path with another trust store if it is
    // invalid. libcurl validates the file when an actual TLS transfer is
    // performed.
    return explicit_path;
  }
  static constexpr std::array paths{
      std::string_view{"/etc/ssl/certs/ca-certificates.crt"},
      std::string_view{"/etc/pki/tls/certs/ca-bundle.crt"},
      std::string_view{"/etc/ssl/cert.pem"}};
  for (const auto path : paths) {
    if (is_readable(path)) {
      return path;
    }
  }
  return std::nullopt;
}

template <class IsReadable>
bool configure_ca_bundle(CURL *handle, std::string_view explicit_path,
                         IsReadable is_readable) {
  const auto bundle = select_ca_bundle(explicit_path, std::move(is_readable));
  if (!bundle) {
    return true;
  }
  // CURLOPT_CAINFO copies its argument. A string_view need not be NUL
  // terminated.
  const std::string path(*bundle);
  return curl_easy_setopt(handle, CURLOPT_CAINFO, path.c_str()) == CURLE_OK;
}

class CurlRuntime final : public Runtime {
public:
  CurlRuntime() : global_(curl_global()) {}

  HttpResponse request(const HttpRequest &request) override {
    HttpResponse response;
    response.error = TransportError::Failure;
    if (request.timeout.count() <= 0) {
      response.error = TransportError::Timeout;
      return response;
    }
    if ((!request.url.starts_with("http://") &&
         !request.url.starts_with("https://")) ||
        request.token.find_first_of("\r\n") != std::string::npos ||
        (request.method != "GET" && request.method != "POST")) {
      return response;
    }

    using EasyHandle = std::unique_ptr<CURL, decltype(&curl_easy_cleanup)>;
    using HeaderList =
        std::unique_ptr<curl_slist, decltype(&curl_slist_free_all)>;
    EasyHandle handle(curl_easy_init(), curl_easy_cleanup);
    HeaderList headers(nullptr, curl_slist_free_all);
    if (!handle) {
      return response;
    }

    const auto append_header = [&headers](const char *value) {
      auto *next = curl_slist_append(headers.get(), value);
      if (next == nullptr) {
        return false;
      }
      (void)headers.release();
      headers.reset(next);
      return true;
    };
    const auto authorization = "Authorization: Bearer " + request.token;
    if (!append_header(authorization.c_str()) ||
        !append_header("Accept: application/json") ||
        (request.body.has_value() &&
         !append_header("Content-Type: application/json"))) {
      return response;
    }

    const auto timeout_ms = static_cast<long>(std::min(
        request.timeout.count(), static_cast<std::chrono::milliseconds::rep>(
                                     std::numeric_limits<long>::max())));
    if (curl_easy_setopt(handle.get(), CURLOPT_URL, request.url.c_str()) !=
            CURLE_OK ||
        curl_easy_setopt(handle.get(), CURLOPT_HTTPHEADER, headers.get()) !=
            CURLE_OK ||
        curl_easy_setopt(handle.get(), CURLOPT_TIMEOUT_MS, timeout_ms) !=
            CURLE_OK ||
        curl_easy_setopt(handle.get(), CURLOPT_CONNECTTIMEOUT_MS, timeout_ms) !=
            CURLE_OK ||
        curl_easy_setopt(handle.get(), CURLOPT_NOSIGNAL, 1L) != CURLE_OK ||
        curl_easy_setopt(handle.get(), CURLOPT_PATH_AS_IS, 1L) != CURLE_OK ||
        curl_easy_setopt(handle.get(), CURLOPT_FOLLOWLOCATION, 0L) !=
            CURLE_OK ||
        curl_easy_setopt(handle.get(), CURLOPT_WRITEFUNCTION, receive_body) !=
            CURLE_OK ||
        curl_easy_setopt(handle.get(), CURLOPT_WRITEDATA, &response.body) !=
            CURLE_OK) {
      return response;
    }

    if (!restrict_http_protocols(handle.get())) {
      return response;
    }

#ifdef __linux__
    // Wheels can bundle a libcurl built on an RPM system whose compiled CA path
    // does not exist on the host distribution. Select the host's trust bundle;
    // SSL_CERT_FILE is an application override, not a libcurl environment
    // option. https://curl.se/libcurl/c/CURLOPT_CAINFO.html
    const auto *ca_override = std::getenv("SSL_CERT_FILE");
    if (!configure_ca_bundle(handle.get(),
                             ca_override == nullptr
                                 ? std::string_view{}
                                 : std::string_view{ca_override},
                             [](std::string_view path) {
                               return static_cast<bool>(std::ifstream(
                                   std::string(path), std::ios::binary));
                             })) {
      return response;
    }
#endif

    if (request.method == "POST") {
      const auto body_size =
          request.body.has_value() ? request.body->size() : 0;
      if (body_size >
          static_cast<size_t>(std::numeric_limits<curl_off_t>::max())) {
        return response;
      }
      const auto *body = request.body.has_value() ? request.body->c_str() : "";
      if (curl_easy_setopt(handle.get(), CURLOPT_POST, 1L) != CURLE_OK ||
          curl_easy_setopt(handle.get(), CURLOPT_POSTFIELDS, body) !=
              CURLE_OK ||
          curl_easy_setopt(handle.get(), CURLOPT_POSTFIELDSIZE_LARGE,
                           static_cast<curl_off_t>(body_size)) != CURLE_OK) {
        return response;
      }
    }

    const auto result = curl_easy_perform(handle.get());
    if (result == CURLE_OPERATION_TIMEDOUT) {
      response.error = TransportError::Timeout;
    } else if (result == CURLE_OK &&
               curl_easy_getinfo(handle.get(), CURLINFO_RESPONSE_CODE,
                                 &response.status_code) == CURLE_OK) {
      response.error = TransportError::None;
    }
    return response;
  }

  [[nodiscard]] Clock::time_point now() const override { return Clock::now(); }

  void sleep_for(std::chrono::milliseconds duration) override {
    std::this_thread::sleep_for(duration);
  }

private:
  std::shared_ptr<CurlGlobal> global_;
};

#ifdef PCVL_QDMI_TESTING
thread_local std::shared_ptr<Runtime> runtime_override;
#endif

} // namespace

std::shared_ptr<Runtime> make_runtime() {
#ifdef PCVL_QDMI_TESTING
  if (runtime_override) {
    return runtime_override;
  }
#endif
  return std::make_shared<CurlRuntime>();
}

#ifdef PCVL_QDMI_TESTING
void set_runtime_for_testing(std::shared_ptr<Runtime> runtime) {
  runtime_override = std::move(runtime);
}
#endif

} // namespace pcvl

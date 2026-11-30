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

#include <cstdarg>
#include <curl/curl.h>
#include <gtest/gtest.h>
#include <string>
#include <vector>

namespace {
// These option IDs are stable libcurl ABI values. Using the legacy ID avoids
// deprecation diagnostics outside the production helper's scoped suppression.
constexpr int PROTOCOLS_OPTION = 181;
constexpr int PROTOCOLS_STRING_OPTION = 10318;
constexpr int CAINFO_OPTION = 10065;

struct SimulatedCurl {
  curl_version_info_data version{};
  bool null_version = false;
  CURLcode string_result = CURLE_OK;
  CURLcode mask_result = CURLE_OK;
  CURLcode ca_result = CURLE_OK;
  std::vector<std::string> ca_paths;
  std::vector<std::string> protocol_strings;
  std::vector<long> protocol_masks;
};
SimulatedCurl simulated;

[[maybe_unused]] curl_version_info_data *simulated_version(CURLversion) {
  return simulated.null_version ? nullptr : &simulated.version;
}

CURLcode simulated_setopt(CURL *, int option, ...) {
  va_list arguments;
  va_start(arguments, option);
  if (option == PROTOCOLS_STRING_OPTION) {
    const auto *text = va_arg(arguments, const char *);
    simulated.protocol_strings.emplace_back(text);
    va_end(arguments);
    return simulated.string_result;
  }
  if (option == PROTOCOLS_OPTION) {
    simulated.protocol_masks.push_back(va_arg(arguments, long));
    va_end(arguments);
    return simulated.mask_result;
  }
  if (option == CAINFO_OPTION) {
    simulated.ca_paths.emplace_back(va_arg(arguments, const char *));
    va_end(arguments);
    return simulated.ca_result;
  }
  va_end(arguments);
  ADD_FAILURE() << "Unexpected libcurl option in protocol-only test: "
                << option;
  return CURLE_UNKNOWN_OPTION;
}
} // namespace

// Compile the production helper in an isolated executable. Only these two curl
// calls are simulated; no production symbol or runtime factory is exported for
// testing, and no CurlRuntime instance/request is ever created here.
#undef curl_easy_setopt
#define curl_easy_setopt simulated_setopt
#define curl_version_info simulated_version
#include "../src/runtime.cpp"
#undef curl_version_info
#undef curl_easy_setopt

namespace {
class CurlRuntimeCompatibilityTest : public ::testing::Test {
protected:
  void SetUp() override {
    simulated = {};
    simulated.version.version_num = 0x080701;
  }
  static void expect_mask_only() {
    EXPECT_TRUE(simulated.protocol_strings.empty());
    EXPECT_EQ(simulated.protocol_masks,
              (std::vector<long>{
                  static_cast<long>(CURLPROTO_HTTP | CURLPROTO_HTTPS)}));
  }
};

TEST_F(CurlRuntimeCompatibilityTest,
       OlderLoadedLibraryUsesCompleteLegacyAllowlist) {
  simulated.version.version_num = 0x074001;
  EXPECT_TRUE(pcvl::restrict_http_protocols(nullptr));
  expect_mask_only();
}

TEST_F(CurlRuntimeCompatibilityTest, NullVersionSafelyUsesLegacyAllowlist) {
  simulated.null_version = true;
  EXPECT_TRUE(pcvl::restrict_http_protocols(nullptr));
  expect_mask_only();
}

TEST_F(CurlRuntimeCompatibilityTest, LegacyFailureIsNeverAccepted) {
  simulated.version.version_num = 0x074001;
  simulated.mask_result = CURLE_UNKNOWN_OPTION;
  EXPECT_FALSE(pcvl::restrict_http_protocols(nullptr));
  expect_mask_only();
}

#if LIBCURL_VERSION_NUM >= 0x075500
TEST_F(CurlRuntimeCompatibilityTest, ModernLoadedLibraryUsesProtocolStrings) {
  EXPECT_TRUE(pcvl::restrict_http_protocols(nullptr));
  EXPECT_EQ(simulated.protocol_strings,
            (std::vector<std::string>{"http,https"}));
  EXPECT_TRUE(simulated.protocol_masks.empty());
}

TEST_F(CurlRuntimeCompatibilityTest,
       ProtocolStringsAreUsedAtTheirExactIntroductionVersion) {
  simulated.version.version_num = 0x075500;
  EXPECT_TRUE(pcvl::restrict_http_protocols(nullptr));
  EXPECT_EQ(simulated.protocol_strings,
            (std::vector<std::string>{"http,https"}));
  EXPECT_TRUE(simulated.protocol_masks.empty());
}

TEST_F(CurlRuntimeCompatibilityTest,
       UnknownModernOptionFallsBackToCompleteLegacyAllowlist) {
  simulated.string_result = CURLE_UNKNOWN_OPTION;
  EXPECT_TRUE(pcvl::restrict_http_protocols(nullptr));
  EXPECT_EQ(simulated.protocol_strings,
            (std::vector<std::string>{"http,https"}));
  EXPECT_EQ(
      simulated.protocol_masks,
      (std::vector<long>{static_cast<long>(CURLPROTO_HTTP | CURLPROTO_HTTPS)}));
}

TEST_F(CurlRuntimeCompatibilityTest,
       OtherModernFailureIsStrictAndDoesNotTryFallback) {
  simulated.string_result = CURLE_UNSUPPORTED_PROTOCOL;
  EXPECT_FALSE(pcvl::restrict_http_protocols(nullptr));
  EXPECT_EQ(simulated.protocol_strings,
            (std::vector<std::string>{"http,https"}));
  EXPECT_TRUE(simulated.protocol_masks.empty());
}

TEST_F(CurlRuntimeCompatibilityTest,
       FailedFallbackAfterUnknownModernOptionRemainsFailure) {
  simulated.string_result = CURLE_UNKNOWN_OPTION;
  simulated.mask_result = CURLE_UNSUPPORTED_PROTOCOL;
  EXPECT_FALSE(pcvl::restrict_http_protocols(nullptr));
  EXPECT_EQ(simulated.protocol_strings,
            (std::vector<std::string>{"http,https"}));
  EXPECT_EQ(
      simulated.protocol_masks,
      (std::vector<long>{static_cast<long>(CURLPROTO_HTTP | CURLPROTO_HTTPS)}));
}
#endif

class CurlTrustStoreCompatibilityTest : public CurlRuntimeCompatibilityTest {};

TEST_F(CurlTrustStoreCompatibilityTest,
       ExplicitCaFileTakesPriorityWithoutProbingDefaults) {
  const auto selected =
      pcvl::select_ca_bundle("/configured/ca.pem", [](std::string_view) {
        ADD_FAILURE()
            << "An explicit SSL_CERT_FILE must not trigger a fallback lookup";
        return false;
      });
  ASSERT_TRUE(selected.has_value());
  EXPECT_EQ(*selected, "/configured/ca.pem");
}

TEST_F(CurlTrustStoreCompatibilityTest,
       UbuntuCaFileIsPreferredOverTheBundledRpmDefault) {
  std::vector<std::string> checked;
  const auto selected = pcvl::select_ca_bundle("", [&](std::string_view path) {
    checked.emplace_back(path);
    return true;
  });
  ASSERT_TRUE(selected.has_value());
  EXPECT_EQ(*selected, "/etc/ssl/certs/ca-certificates.crt");
  EXPECT_EQ(checked,
            (std::vector<std::string>{"/etc/ssl/certs/ca-certificates.crt"}));
}

TEST_F(CurlTrustStoreCompatibilityTest,
       RhelCaFileIsUsedWhenTheUbuntuFileIsAbsent) {
  std::vector<std::string> checked;
  const auto selected = pcvl::select_ca_bundle("", [&](std::string_view path) {
    checked.emplace_back(path);
    return path == "/etc/pki/tls/certs/ca-bundle.crt";
  });
  ASSERT_TRUE(selected.has_value());
  EXPECT_EQ(*selected, "/etc/pki/tls/certs/ca-bundle.crt");
  EXPECT_EQ(checked,
            (std::vector<std::string>{"/etc/ssl/certs/ca-certificates.crt",
                                      "/etc/pki/tls/certs/ca-bundle.crt"}));
}

TEST_F(CurlTrustStoreCompatibilityTest,
       AlpineOrArchCaFileIsTheLastSystemCandidate) {
  std::vector<std::string> checked;
  const auto selected = pcvl::select_ca_bundle("", [&](std::string_view path) {
    checked.emplace_back(path);
    return path == "/etc/ssl/cert.pem";
  });
  ASSERT_TRUE(selected.has_value());
  EXPECT_EQ(*selected, "/etc/ssl/cert.pem");
  EXPECT_EQ(checked,
            (std::vector<std::string>{"/etc/ssl/certs/ca-certificates.crt",
                                      "/etc/pki/tls/certs/ca-bundle.crt",
                                      "/etc/ssl/cert.pem"}));
}

TEST_F(CurlTrustStoreCompatibilityTest,
       MissingCandidatesLeaveLibcurlDefaultsUntouched) {
  EXPECT_FALSE(pcvl::select_ca_bundle("", [](std::string_view) {
                 return false;
               }).has_value());
  EXPECT_TRUE(pcvl::configure_ca_bundle(
      nullptr, "", [](std::string_view) { return false; }));
  EXPECT_TRUE(simulated.ca_paths.empty());
  EXPECT_TRUE(simulated.protocol_masks.empty());
  EXPECT_TRUE(simulated.protocol_strings.empty());
}

TEST_F(CurlTrustStoreCompatibilityTest,
       AnExplicitUnusablePathIsNeverSilentlyReplaced) {
  EXPECT_TRUE(pcvl::configure_ca_bundle(
      nullptr, "/missing/explicit-ca.pem", [](std::string_view) {
        ADD_FAILURE()
            << "SSL_CERT_FILE must remain authoritative even if unavailable";
        return true;
      }));
  EXPECT_EQ(simulated.ca_paths,
            (std::vector<std::string>{"/missing/explicit-ca.pem"}));
}

TEST_F(CurlTrustStoreCompatibilityTest,
       CaOptionConfigurationFailureIsNotIgnored) {
  simulated.ca_result = CURLE_UNKNOWN_OPTION;
  EXPECT_FALSE(pcvl::configure_ca_bundle(
      nullptr, "/configured/ca.pem", [](std::string_view) { return false; }));
  EXPECT_EQ(simulated.ca_paths,
            (std::vector<std::string>{"/configured/ca.pem"}));
}

TEST_F(CurlTrustStoreCompatibilityTest,
       CaPathViewIsNullTerminatedBeforeCallingLibcurl) {
  const std::string storage =
      "/configured/ca.pem followed by bytes outside the view";
  const auto view = std::string_view(storage).substr(
      0, std::string_view("/configured/ca.pem").size());
  EXPECT_TRUE(pcvl::configure_ca_bundle(
      nullptr, view, [](std::string_view) { return false; }));
  EXPECT_EQ(simulated.ca_paths,
            (std::vector<std::string>{"/configured/ca.pem"}));
}

TEST_F(CurlTrustStoreCompatibilityTest,
       SelectedSystemCaPathIsPassedUsingOnlyCaInfo) {
  EXPECT_TRUE(pcvl::configure_ca_bundle(nullptr, "", [](std::string_view path) {
    return path == "/etc/ssl/certs/ca-certificates.crt";
  }));
  EXPECT_EQ(simulated.ca_paths,
            (std::vector<std::string>{"/etc/ssl/certs/ca-certificates.crt"}));
  EXPECT_TRUE(simulated.protocol_masks.empty());
  EXPECT_TRUE(simulated.protocol_strings.empty());
}

} // namespace

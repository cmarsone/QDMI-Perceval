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

#pragma once

#include <chrono>
#include <memory>
#include <optional>
#include <string>

namespace pcvl {

using Clock = std::chrono::steady_clock;

enum class TransportError { None, Timeout, Failure };

struct HttpRequest {
  std::string method;
  std::string url;
  std::string token;
  std::optional<std::string> body;
  std::chrono::milliseconds timeout{10000};
};

struct HttpResponse {
  TransportError error = TransportError::None;
  long status_code = 0;
  std::string body;
};

class Runtime {
public:
  virtual ~Runtime() = default;
  virtual HttpResponse request(const HttpRequest &request) = 0;
  [[nodiscard]] virtual Clock::time_point now() const = 0;
  virtual void sleep_for(std::chrono::milliseconds duration) = 0;
};

std::shared_ptr<Runtime> make_runtime();

#ifdef PCVL_QDMI_TESTING
// The override applies to subsequently created runtimes in this thread only.
void set_runtime_for_testing(std::shared_ptr<Runtime> runtime);
#endif

} // namespace pcvl

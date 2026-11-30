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

#include <memory>

namespace {
std::weak_ptr<pcvl::Runtime> current_runtime;
}

extern "C" void PCVL_QDMI_test_set_runtime(pcvl::Runtime *runtime) {
  if (runtime == nullptr) {
    pcvl::set_runtime_for_testing(nullptr);
    current_runtime.reset();
    return;
  }
  auto borrowed =
      std::shared_ptr<pcvl::Runtime>(runtime, [](pcvl::Runtime *) {});
  current_runtime = borrowed;
  pcvl::set_runtime_for_testing(std::move(borrowed));
}

extern "C" std::size_t PCVL_QDMI_test_runtime_references() {
  return static_cast<std::size_t>(current_runtime.use_count());
}

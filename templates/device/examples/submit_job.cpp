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

#include "enum_strings.hpp"
#include "pcvl_qdmi/device.h"

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>

namespace {

int set_string_parameter(PCVL_QDMI_Device_Session session,
                         const QDMI_Device_Session_Parameter param,
                         const std::string &value) {
  return PCVL_QDMI_device_session_set_parameter(
      session, param, value.size() + 1, value.c_str());
}

std::string read_file(const char *path) {
  std::ifstream file(path);
  if (!file) {
    return {};
  }
  std::ostringstream contents;
  contents << file.rdbuf();
  if (file.bad() || contents.bad()) {
    return {};
  }
  return contents.str();
}

void print_status_error(const std::string &label, const int status) {
  std::cerr << label << " failed with "
            << pcvl_qdmi::status_code_to_string(status) << " (" << status
            << ")\n";
}

} // namespace

bool initialize_device_session(const std::string url, const std::string token,
                               const std::string platform_name, int &status,
                               PCVL_QDMI_Device_Session &session,
                               int &exit_value) {
  session = nullptr;
  status = PCVL_QDMI_device_session_alloc(&session);
  if (status != QDMI_SUCCESS) {
    print_status_error("PCVL_QDMI_device_session_alloc", status);
    PCVL_QDMI_device_finalize();
    exit_value = EXIT_FAILURE;
    return true;
  }

  status =
      set_string_parameter(session, QDMI_DEVICE_SESSION_PARAMETER_BASEURL, url);
  if (status != QDMI_SUCCESS) {
    print_status_error("QDMI_DEVICE_SESSION_PARAMETER_BASEURL", status);
    PCVL_QDMI_device_session_free(session);
    PCVL_QDMI_device_finalize();
    exit_value = EXIT_FAILURE;
    return true;
  }
  status =
      set_string_parameter(session, QDMI_DEVICE_SESSION_PARAMETER_TOKEN, token);
  if (status != QDMI_SUCCESS) {
    print_status_error("QDMI_DEVICE_SESSION_PARAMETER_TOKEN", status);
    PCVL_QDMI_device_session_free(session);
    PCVL_QDMI_device_finalize();
    exit_value = EXIT_FAILURE;
    return true;
  }
  status = set_string_parameter(session, QDMI_DEVICE_SESSION_PARAMETER_CUSTOM1,
                                platform_name);
  if (status != QDMI_SUCCESS) {
    print_status_error("QDMI_DEVICE_SESSION_PARAMETER_CUSTOM1", status);
    PCVL_QDMI_device_session_free(session);
    PCVL_QDMI_device_finalize();
    exit_value = EXIT_FAILURE;
    return true;
  }

  status = PCVL_QDMI_device_session_init(session);
  if (status != QDMI_SUCCESS) {
    print_status_error("PCVL_QDMI_device_session_init", status);
    PCVL_QDMI_device_session_free(session);
    PCVL_QDMI_device_finalize();
    exit_value = EXIT_FAILURE;
    return true;
  }
  return false;
}

int main(int argc, char **argv) {
  if (argc != 5) {
    std::cerr << "Usage: qdmi-perceval-job-example <url> <token> "
                 "<platform_name> <payload.json>\n";
    return EXIT_FAILURE;
  }

  const std::string url = argv[1];
  const std::string token = argv[2];
  const std::string platform_name = argv[3];
  const std::string payload = read_file(argv[4]);
  if (payload.empty()) {
    std::cerr << "Failed to read payload file or payload is empty\n";
    return EXIT_FAILURE;
  }

  int status = PCVL_QDMI_device_initialize();
  if (status != QDMI_SUCCESS) {
    print_status_error("PCVL_QDMI_device_initialize", status);
    return EXIT_FAILURE;
  }

  PCVL_QDMI_Device_Session session;
  int exit_value;
  if (initialize_device_session(url, token, platform_name, status, session,
                                exit_value))
    return exit_value;

  PCVL_QDMI_Device_Job job = nullptr;
  status = PCVL_QDMI_device_session_create_device_job(session, &job);
  if (status != QDMI_SUCCESS) {
    print_status_error("PCVL_QDMI_device_session_create_device_job", status);
    PCVL_QDMI_device_session_free(session);
    PCVL_QDMI_device_finalize();
    return EXIT_FAILURE;
  }

  const QDMI_Program_Format format = QDMI_PROGRAM_FORMAT_CUSTOM1;
  status = PCVL_QDMI_device_job_set_parameter(
      job, QDMI_DEVICE_JOB_PARAMETER_PROGRAMFORMAT, sizeof(format), &format);
  if (status != QDMI_SUCCESS) {
    print_status_error("QDMI_DEVICE_JOB_PARAMETER_PROGRAMFORMAT", status);
    PCVL_QDMI_device_job_free(job);
    PCVL_QDMI_device_session_free(session);
    PCVL_QDMI_device_finalize();
    return EXIT_FAILURE;
  }

  status = PCVL_QDMI_device_job_set_parameter(
      job, QDMI_DEVICE_JOB_PARAMETER_PROGRAM, payload.size(), payload.data());
  if (status != QDMI_SUCCESS) {
    print_status_error("QDMI_DEVICE_JOB_PARAMETER_PROGRAM", status);
    PCVL_QDMI_device_job_free(job);
    PCVL_QDMI_device_session_free(session);
    PCVL_QDMI_device_finalize();
    return EXIT_FAILURE;
  }

  status = PCVL_QDMI_device_job_submit(job);
  if (status != QDMI_SUCCESS) {
    print_status_error("PCVL_QDMI_device_job_submit", status);
    PCVL_QDMI_device_job_free(job);
    PCVL_QDMI_device_session_free(session);
    PCVL_QDMI_device_finalize();
    return EXIT_FAILURE;
  }

  size_t job_id_size = 0;
  status = PCVL_QDMI_device_job_query_property(job, QDMI_DEVICE_JOB_PROPERTY_ID,
                                               0, nullptr, &job_id_size);
  if (status != QDMI_SUCCESS) {
    print_status_error("PCVL_QDMI_device_job_query_property(ID:size)", status);
    PCVL_QDMI_device_job_free(job);
    PCVL_QDMI_device_session_free(session);
    PCVL_QDMI_device_finalize();
    return EXIT_FAILURE;
  }

  std::string job_id(job_id_size == 0 ? 0 : job_id_size - 1, '\0');
  status = PCVL_QDMI_device_job_query_property(job, QDMI_DEVICE_JOB_PROPERTY_ID,
                                               job_id.size() + 1, job_id.data(),
                                               nullptr);
  if (status != QDMI_SUCCESS) {
    print_status_error("PCVL_QDMI_device_job_query_property(ID:data)", status);
    PCVL_QDMI_device_job_free(job);
    PCVL_QDMI_device_session_free(session);
    PCVL_QDMI_device_finalize();
    return EXIT_FAILURE;
  }

  std::cout << "Job submitted with id: " << job_id << "\nPolling status...\n";
  QDMI_Job_Status job_status = QDMI_JOB_STATUS_CREATED;
  while (true) {
    status = PCVL_QDMI_device_job_check(job, &job_status);
    if (status != QDMI_SUCCESS) {
      print_status_error("PCVL_QDMI_device_job_check", status);
      PCVL_QDMI_device_job_free(job);
      PCVL_QDMI_device_session_free(session);
      PCVL_QDMI_device_finalize();
      return EXIT_FAILURE;
    }

    std::cout << "Status: " << pcvl_qdmi::enum_to_string(job_status) << '\n';
    if (job_status == QDMI_JOB_STATUS_DONE) {
      break;
    }
    if (job_status == QDMI_JOB_STATUS_CANCELED ||
        job_status == QDMI_JOB_STATUS_FAILED) {
      std::cerr << "Job finished unsuccessfully\n";
      PCVL_QDMI_device_job_free(job);
      PCVL_QDMI_device_session_free(session);
      PCVL_QDMI_device_finalize();
      return EXIT_FAILURE;
    }
    std::this_thread::sleep_for(std::chrono::seconds(1));
  }

  size_t raw_size = 0;
  status = PCVL_QDMI_device_job_get_results(job, QDMI_JOB_RESULT_CUSTOM1, 0,
                                            nullptr, &raw_size);
  if (status != QDMI_SUCCESS) {
    print_status_error("PCVL_QDMI_device_job_get_results(CUSTOM1:size)",
                       status);
    PCVL_QDMI_device_job_free(job);
    PCVL_QDMI_device_session_free(session);
    PCVL_QDMI_device_finalize();
    return EXIT_FAILURE;
  }
  std::string raw_result(raw_size == 0 ? 0 : raw_size - 1, '\0');
  status = PCVL_QDMI_device_job_get_results(job, QDMI_JOB_RESULT_CUSTOM1,
                                            raw_result.size() + 1,
                                            raw_result.data(), nullptr);
  if (status != QDMI_SUCCESS) {
    print_status_error("PCVL_QDMI_device_job_get_results(CUSTOM1:data)",
                       status);
    PCVL_QDMI_device_job_free(job);
    PCVL_QDMI_device_session_free(session);
    PCVL_QDMI_device_finalize();
    return EXIT_FAILURE;
  }

  size_t serialized_size = 0;
  status = PCVL_QDMI_device_job_get_results(job, QDMI_JOB_RESULT_CUSTOM2, 0,
                                            nullptr, &serialized_size);
  if (status == QDMI_SUCCESS && serialized_size > 0) {
    std::string serialized_result(serialized_size - 1, '\0');
    status = PCVL_QDMI_device_job_get_results(
        job, QDMI_JOB_RESULT_CUSTOM2, serialized_result.size() + 1,
        serialized_result.data(), nullptr);
    if (status == QDMI_SUCCESS) {
      std::cout << "\nSerialized Perceval results:\n"
                << serialized_result << "\n";
    }
  }

  std::cout << "\nRaw result response:\n" << raw_result << "\n";

  PCVL_QDMI_device_job_free(job);
  PCVL_QDMI_device_session_free(session);
  PCVL_QDMI_device_finalize();
  return EXIT_SUCCESS;
}

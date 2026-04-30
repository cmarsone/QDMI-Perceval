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

#include "pcvl_qdmi/device.h"
#include "enum_strings.hpp"

#include <cstddef>
#include <gtest/gtest.h>
#include <ostream>
#include <string>
#include <vector>

#define ASSERT_QDMI_STATUS_EQ(expr, expected)                                  \
  do {                                                                         \
    const int actual_value_ = (expr);                                          \
    const int expected_value_ = (expected);                                    \
    ASSERT_EQ(actual_value_, expected_value_)                                  \
        << "actual=" << pcvl_qdmi::status_code_to_string(actual_value_)        \
        << ", expected=" << pcvl_qdmi::status_code_to_string(expected_value_); \
  } while (false)

#define EXPECT_QDMI_STATUS_EQ(expr, expected)                                  \
  do {                                                                         \
    const int actual_value_ = (expr);                                          \
    const int expected_value_ = (expected);                                    \
    EXPECT_EQ(actual_value_, expected_value_)                                  \
        << "actual=" << pcvl_qdmi::status_code_to_string(actual_value_)        \
        << ", expected=" << pcvl_qdmi::status_code_to_string(expected_value_); \
  } while (false)

void PrintTo(const QDMI_Device_Session_Parameter value, std::ostream *os) {
  *os << pcvl_qdmi::enum_to_string(value);
}

void PrintTo(const QDMI_Device_Job_Parameter value, std::ostream *os) {
  *os << pcvl_qdmi::enum_to_string(value);
}

void PrintTo(const QDMI_Device_Job_Property value, std::ostream *os) {
  *os << pcvl_qdmi::enum_to_string(value);
}

void PrintTo(const QDMI_Device_Property value, std::ostream *os) {
  *os << pcvl_qdmi::enum_to_string(value);
}

void PrintTo(const QDMI_Program_Format value, std::ostream *os) {
  *os << pcvl_qdmi::enum_to_string(value);
}

void PrintTo(const QDMI_Job_Result value, std::ostream *os) {
  *os << pcvl_qdmi::enum_to_string(value);
}

void PrintTo(const QDMI_Job_Status value, std::ostream *os) {
  *os << pcvl_qdmi::enum_to_string(value);
}

void PrintTo(const QDMI_Device_Status value, std::ostream *os) {
  *os << pcvl_qdmi::enum_to_string(value);
}

class QDMIImplementationTest : public ::testing::Test {
protected:
  PCVL_QDMI_Device_Session session = nullptr;

  void SetUp() override {
    const int init_status = PCVL_QDMI_device_initialize();
    ASSERT_EQ(init_status, QDMI_SUCCESS)
        << "actual=" << pcvl_qdmi::status_code_to_string(init_status)
        << ", expected=" << pcvl_qdmi::status_code_to_string(QDMI_SUCCESS)
        << "Failed to initialize the device";

    const int alloc_status = PCVL_QDMI_device_session_alloc(&session);
    ASSERT_EQ(alloc_status, QDMI_SUCCESS)
        << "actual=" << pcvl_qdmi::status_code_to_string(alloc_status)
        << ", expected=" << pcvl_qdmi::status_code_to_string(QDMI_SUCCESS)
        << "Failed to allocate a session";

    const std::string url = "https://api.cloud.quandela.com";
    const std::string token = "xxx";
    const std::string platform_name = "sim:ascella";
    PCVL_QDMI_device_session_set_parameter(
        session, QDMI_DEVICE_SESSION_PARAMETER_BASEURL, url.length(),
        url.c_str());
    PCVL_QDMI_device_session_set_parameter(session,
                                           QDMI_DEVICE_SESSION_PARAMETER_TOKEN,
                                           token.length(), token.c_str());
    PCVL_QDMI_device_session_set_parameter(
        session, QDMI_DEVICE_SESSION_PARAMETER_CUSTOM1, platform_name.length(),
        platform_name.c_str());

    const int session_init_status = PCVL_QDMI_device_session_init(session);
    ASSERT_EQ(session_init_status, QDMI_SUCCESS)
        << "actual="
        << pcvl_qdmi::status_code_to_string(session_init_status)
        << ", expected=" << pcvl_qdmi::status_code_to_string(QDMI_SUCCESS)
        << "Failed to initialize a session. Potential errors: Wrong or missing "
           "authentication information, device status is offline, or in "
           "maintenance. To provide credentials, take a look in " __FILE__
        << (__LINE__ - 4);
  }

  void TearDown() override { PCVL_QDMI_device_finalize(); }
};

TEST_F(QDMIImplementationTest, SessionSetParameterImplemented) {
  ASSERT_QDMI_STATUS_EQ(PCVL_QDMI_device_session_set_parameter(
                            session, QDMI_DEVICE_SESSION_PARAMETER_MAX, 0,
                            nullptr),
                        QDMI_ERROR_INVALIDARGUMENT);
}

TEST_F(QDMIImplementationTest, JobCreateImplemented) {
  PCVL_QDMI_Device_Job job = nullptr;
  ASSERT_NE(PCVL_QDMI_device_session_create_device_job(session, &job),
            QDMI_ERROR_NOTIMPLEMENTED);
  PCVL_QDMI_device_job_free(job);
}

TEST_F(QDMIImplementationTest, JobSetParameterImplemented) {
  PCVL_QDMI_Device_Job job = nullptr;
  ASSERT_QDMI_STATUS_EQ(
      PCVL_QDMI_device_session_create_device_job(session, &job), QDMI_SUCCESS);
  ASSERT_QDMI_STATUS_EQ(PCVL_QDMI_device_job_set_parameter(
                            job, QDMI_DEVICE_JOB_PARAMETER_MAX, 0, nullptr),
                        QDMI_ERROR_INVALIDARGUMENT);

  const std::string job_payload = R"({
          "job_name": "Test create job",
          "max_duration": 1,
          "payload": {
            "command": "sample_count",
            "max_shots": 1000
          },
          "pcvl_version": "1.0.0",
          "platform_id": "e576e49c-7b1a-470b-9613-e04e406b40f6",
          "process_id": "process id"
        })";

  ASSERT_QDMI_STATUS_EQ(
      PCVL_QDMI_device_job_set_parameter(
          job, QDMI_DEVICE_JOB_PARAMETER_PROGRAM, job_payload.size(),
          job_payload.c_str()),
      QDMI_SUCCESS);

  PCVL_QDMI_device_job_free(job);
}

TEST_F(QDMIImplementationTest, JobQueryPropertyImplemented) {
  PCVL_QDMI_Device_Job job = nullptr;
  ASSERT_QDMI_STATUS_EQ(
      PCVL_QDMI_device_session_create_device_job(session, &job), QDMI_SUCCESS);
  ASSERT_QDMI_STATUS_EQ(PCVL_QDMI_device_job_query_property(
                            job, QDMI_DEVICE_JOB_PROPERTY_MAX, 0, nullptr,
                            nullptr),
                        QDMI_ERROR_INVALIDARGUMENT);
  PCVL_QDMI_device_job_free(job);
}

TEST_F(QDMIImplementationTest, JobSubmitImplemented) {
  PCVL_QDMI_Device_Job job = nullptr;

  const std::string job_payload = R"({
          "job_name": "Test create job",
          "max_duration": 1,
          "payload": {
            "command": "sample_count",
            "max_shots": 1000
          },
          "pcvl_version": "1.0.0",
          "platform_id": "e576e49c-7b1a-470b-9613-e04e406b40f6",
          "process_id": "process id"
        })";

  ASSERT_QDMI_STATUS_EQ(
      PCVL_QDMI_device_session_create_device_job(session, &job), QDMI_SUCCESS);

  ASSERT_QDMI_STATUS_EQ(
      PCVL_QDMI_device_job_set_parameter(
          job, QDMI_DEVICE_JOB_PARAMETER_PROGRAM, job_payload.size(),
          job_payload.c_str()),
      QDMI_SUCCESS);

  ASSERT_QDMI_STATUS_EQ(PCVL_QDMI_device_job_submit(job), QDMI_SUCCESS);
  PCVL_QDMI_device_job_free(job);
}

TEST_F(QDMIImplementationTest, JobCancelImplemented) {
  PCVL_QDMI_Device_Job job = nullptr;
  ASSERT_QDMI_STATUS_EQ(
      PCVL_QDMI_device_session_create_device_job(session, &job), QDMI_SUCCESS);
  ASSERT_NE(PCVL_QDMI_device_job_cancel(job), QDMI_ERROR_NOTIMPLEMENTED);
  PCVL_QDMI_device_job_free(job);
}

TEST_F(QDMIImplementationTest, JobCheckImplemented) {
  PCVL_QDMI_Device_Job job = nullptr;
  QDMI_Job_Status status = QDMI_JOB_STATUS_RUNNING;
  ASSERT_QDMI_STATUS_EQ(
      PCVL_QDMI_device_session_create_device_job(session, &job), QDMI_SUCCESS);
  ASSERT_NE(PCVL_QDMI_device_job_check(job, &status),
            QDMI_ERROR_NOTIMPLEMENTED);
  PCVL_QDMI_device_job_free(job);
}

TEST_F(QDMIImplementationTest, JobWaitImplemented) {
  PCVL_QDMI_Device_Job job = nullptr;
  ASSERT_QDMI_STATUS_EQ(
      PCVL_QDMI_device_session_create_device_job(session, &job), QDMI_SUCCESS);
  ASSERT_NE(PCVL_QDMI_device_job_wait(job, 0), QDMI_ERROR_NOTIMPLEMENTED);
  PCVL_QDMI_device_job_free(job);
}

TEST_F(QDMIImplementationTest, JobGetResultsImplemented) {
  PCVL_QDMI_Device_Job job = nullptr;
  ASSERT_QDMI_STATUS_EQ(
      PCVL_QDMI_device_session_create_device_job(session, &job), QDMI_SUCCESS);
  ASSERT_QDMI_STATUS_EQ(PCVL_QDMI_device_job_get_results(
                            job, QDMI_JOB_RESULT_MAX, 0, nullptr, nullptr),
                        QDMI_ERROR_INVALIDARGUMENT);
  PCVL_QDMI_device_job_free(job);
}

TEST_F(QDMIImplementationTest, QueryDevicePropertyImplemented) {
  ASSERT_QDMI_STATUS_EQ(PCVL_QDMI_device_session_query_device_property(
                            nullptr, QDMI_DEVICE_PROPERTY_NAME, 0, nullptr,
                            nullptr),
                        QDMI_ERROR_INVALIDARGUMENT);
}

TEST_F(QDMIImplementationTest, QuerySitePropertyImplemented) {
  ASSERT_QDMI_STATUS_EQ(PCVL_QDMI_device_session_query_site_property(
                            nullptr, nullptr, QDMI_SITE_PROPERTY_MAX, 0,
                            nullptr, nullptr),
                        QDMI_ERROR_INVALIDARGUMENT);
}

TEST_F(QDMIImplementationTest, QueryOperationPropertyImplemented) {
  ASSERT_QDMI_STATUS_EQ(PCVL_QDMI_device_session_query_operation_property(
                            nullptr, nullptr, 0, nullptr, 0, nullptr,
                            QDMI_OPERATION_PROPERTY_MAX, 0, nullptr, nullptr),
                        QDMI_ERROR_INVALIDARGUMENT);
}

TEST_F(QDMIImplementationTest, QueryDeviceNameImplemented) {
  size_t size = 0;
  ASSERT_EQ(PCVL_QDMI_device_session_query_device_property(
                session, QDMI_DEVICE_PROPERTY_NAME, 0, nullptr, &size),
            QDMI_SUCCESS)
      << "Devices must provide a name";
  std::string value(size - 1, '\0');
  ASSERT_EQ(
      PCVL_QDMI_device_session_query_device_property(
          session, QDMI_DEVICE_PROPERTY_NAME, size, value.data(), nullptr),
      QDMI_SUCCESS)
      << "Devices must provide a name";
  ASSERT_FALSE(value.empty()) << "Devices must provide a name";
}

TEST_F(QDMIImplementationTest, QueryDeviceVersionImplemented) {
  size_t size = 0;
  ASSERT_EQ(PCVL_QDMI_device_session_query_device_property(
                session, QDMI_DEVICE_PROPERTY_VERSION, 0, nullptr, &size),
            QDMI_SUCCESS)
      << "Devices must provide a version";
  std::string value(size - 1, '\0');
  ASSERT_EQ(
      PCVL_QDMI_device_session_query_device_property(
          session, QDMI_DEVICE_PROPERTY_VERSION, size, value.data(), nullptr),
      QDMI_SUCCESS)
      << "Devices must provide a version";
  ASSERT_FALSE(value.empty()) << "Devices must provide a version";
}

TEST_F(QDMIImplementationTest, QueryDeviceLibraryVersionImplemented) {
  size_t size = 0;
  ASSERT_EQ(
      PCVL_QDMI_device_session_query_device_property(
          session, QDMI_DEVICE_PROPERTY_LIBRARYVERSION, 0, nullptr, &size),
      QDMI_SUCCESS)
      << "Devices must provide a library version";
  std::string value(size - 1, '\0');
  ASSERT_EQ(PCVL_QDMI_device_session_query_device_property(
                session, QDMI_DEVICE_PROPERTY_LIBRARYVERSION, size,
                value.data(), nullptr),
            QDMI_SUCCESS)
      << "Devices must provide a library version";
  ASSERT_FALSE(value.empty()) << "Devices must provide a library version";
}

TEST_F(QDMIImplementationTest, QuerySiteIndexImplemented) {
  size_t size = 0;
  ASSERT_EQ(PCVL_QDMI_device_session_query_device_property(
                session, QDMI_DEVICE_PROPERTY_SITES, 0, nullptr, &size),
            QDMI_SUCCESS)
      << "Devices must provide a list of sites";
  std::vector<PCVL_QDMI_Site> sites(size / sizeof(PCVL_QDMI_Site));
  ASSERT_EQ(PCVL_QDMI_device_session_query_device_property(
                session, QDMI_DEVICE_PROPERTY_SITES, size,
                static_cast<void *>(sites.data()), nullptr),
            QDMI_SUCCESS)
      << "Devices must provide a list of sites";
  size_t id = 0;
  for (auto *site : sites) {
    ASSERT_EQ(PCVL_QDMI_device_session_query_site_property(
                  session, site, QDMI_SITE_PROPERTY_INDEX, sizeof(size_t), &id,
                  nullptr),
              QDMI_SUCCESS)
        << "Devices must provide a site id";
  }
}

TEST_F(QDMIImplementationTest, QueryDeviceQubitNum) {
  size_t num_qubits = 0;
  EXPECT_EQ(PCVL_QDMI_device_session_query_device_property(
                session, QDMI_DEVICE_PROPERTY_QUBITSNUM, sizeof(size_t),
                &num_qubits, nullptr),
            QDMI_SUCCESS);
}

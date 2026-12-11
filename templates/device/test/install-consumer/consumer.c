/* SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception */
#include <pcvl_qdmi/device.h>
#include <stdio.h>
#include <string.h>

/* Every query below is resolved locally. No job is submitted. */
int main(void) {
  PCVL_QDMI_Device_Session session = NULL;
  PCVL_QDMI_Device_Job job = NULL;
  PCVL_QDMI_Site sites[2] = {NULL, NULL};
  PCVL_QDMI_Operation operation = NULL;
  size_t count = 0;
  size_t actual = 0;
  size_t bytes = 0;
  const size_t shots = 5;
  char name[3] = {0};
  int result = 1;
  const char profile[] =
      "{\"version\":1,\"encoding\":\"dual_rail\",\"mode_count\":4,"
      "\"qubits\":[{\"index\":7,\"modes\":[0,1]},"
      "{\"index\":12,\"modes\":[2,3]}],\"operations\":[{\"name\":\"rz\","
      "\"qubits_num\":1,\"parameters_num\":1,\"sites\":[[7],[12]]}]}";
  const char program[] =
      "{\"pcvl_version\":\"1.0.0\",\"payload\":{\"command\":\"sample_count\"}}";
  const size_t program_size = sizeof(program);
  const void *program_data = program;
  char returned_program[sizeof(program)];

#define CHECK(call)                                                            \
  do {                                                                         \
    const int status = (call);                                                 \
    if (status != QDMI_SUCCESS) {                                              \
      fprintf(stderr, "%s failed: %d\n", #call, status);                       \
      goto cleanup;                                                            \
    }                                                                          \
  } while (0)
#define REQUIRE(condition)                                                     \
  do {                                                                         \
    if (!(condition)) {                                                        \
      fprintf(stderr, "Check failed: %s\n", #condition);                       \
      goto cleanup;                                                            \
    }                                                                          \
  } while (0)
#define TEXT(parameter, value)                                                 \
  CHECK(PCVL_QDMI_device_session_set_parameter(session, parameter,             \
                                               sizeof(value) - 1, value))

  CHECK(PCVL_QDMI_device_initialize());
  CHECK(PCVL_QDMI_device_session_alloc(&session));
  TEXT(QDMI_DEVICE_SESSION_PARAMETER_BASEURL, "https://artifact.invalid");
  TEXT(QDMI_DEVICE_SESSION_PARAMETER_TOKEN, "offline-artifact-token");
  TEXT(QDMI_DEVICE_SESSION_PARAMETER_CUSTOM1, "local:artifact-test");
  TEXT(QDMI_DEVICE_SESSION_PARAMETER_CUSTOM2, profile);
  CHECK(PCVL_QDMI_device_session_init(session));
  CHECK(PCVL_QDMI_device_session_query_device_property(
      session, QDMI_DEVICE_PROPERTY_QUBITSNUM, sizeof(count), &count, &bytes));
  REQUIRE(count == 2 && bytes == sizeof(count));
  CHECK(PCVL_QDMI_device_session_query_device_property(
      session, QDMI_DEVICE_PROPERTY_SITES, sizeof(sites), sites, &bytes));
  REQUIRE(bytes == sizeof(sites));
  CHECK(PCVL_QDMI_device_session_query_site_property(
      session, sites[0], QDMI_SITE_PROPERTY_INDEX, sizeof(actual), &actual,
      NULL));
  REQUIRE(actual == 7);
  CHECK(PCVL_QDMI_device_session_query_site_property(
      session, sites[1], QDMI_SITE_PROPERTY_INDEX, sizeof(actual), &actual,
      NULL));
  REQUIRE(actual == 12);
  CHECK(PCVL_QDMI_device_session_query_device_property(
      session, QDMI_DEVICE_PROPERTY_OPERATIONS, sizeof(operation), &operation,
      &bytes));
  REQUIRE(bytes == sizeof(operation));
  CHECK(PCVL_QDMI_device_session_query_operation_property(
      session, operation, 0, NULL, 0, NULL, QDMI_OPERATION_PROPERTY_NAME,
      sizeof(name), name, NULL));
  REQUIRE(strcmp(name, "rz") == 0);
  CHECK(PCVL_QDMI_device_session_create_device_job(session, &job));
  CHECK(PCVL_QDMI_device_job_set_programs(
      job, QDMI_PROGRAM_FORMAT_CUSTOM1, 1, &program_size, &program_data));
  CHECK(PCVL_QDMI_device_job_query_property(
      job, QDMI_DEVICE_JOB_PROPERTY_PROGRAMSNUM, sizeof(count), &count,
      &bytes));
  REQUIRE(count == 1 && bytes == sizeof(count));
  CHECK(PCVL_QDMI_device_job_get_program(
      job, 0, sizeof(returned_program), returned_program, &bytes));
  REQUIRE(bytes == sizeof(program) &&
          memcmp(program, returned_program, sizeof(program)) == 0);
  CHECK(PCVL_QDMI_device_job_set_parameter(
      job, QDMI_DEVICE_JOB_PARAMETER_SHOTSNUM, sizeof(shots), &shots));
  CHECK(PCVL_QDMI_device_job_query_property(
      job, QDMI_DEVICE_JOB_PROPERTY_SHOTSNUM, sizeof(actual), &actual, NULL));
  REQUIRE(actual == shots);
  result = 0;

cleanup:
  if (job != NULL) {
    PCVL_QDMI_device_job_free(job);
  }
  if (session != NULL) {
    PCVL_QDMI_device_session_free(session);
  }
  if (PCVL_QDMI_device_finalize() != QDMI_SUCCESS) {
    result = 1;
  }
  return result;
}

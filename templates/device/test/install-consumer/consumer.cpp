// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
#include <cstdlib>
#include <cstring>
#include <memory>
#include <pcvl_qdmi/device.h>
#include <string_view>
#include <vector>

int main() {
  if (PCVL_QDMI_device_initialize() != QDMI_SUCCESS) {
    return EXIT_FAILURE;
  }
  int result = EXIT_FAILURE;
  {
    PCVL_QDMI_Device_Session raw = nullptr;
    if (PCVL_QDMI_device_session_alloc(&raw) == QDMI_SUCCESS) {
      const std::unique_ptr<PCVL_QDMI_Device_Session_impl_d,
                            decltype(&PCVL_QDMI_device_session_free)>
          session(raw, PCVL_QDMI_device_session_free);
      const auto set_text = [&](QDMI_Device_Session_Parameter parameter,
                                const char *value) {
        return PCVL_QDMI_device_session_set_parameter(
            session.get(), parameter, std::strlen(value), value);
      };
      size_t bytes = 0;
      if (set_text(QDMI_DEVICE_SESSION_PARAMETER_BASEURL,
                   "https://artifact.invalid") == QDMI_SUCCESS &&
          set_text(QDMI_DEVICE_SESSION_PARAMETER_TOKEN, "offline-token") ==
              QDMI_SUCCESS &&
          set_text(QDMI_DEVICE_SESSION_PARAMETER_CUSTOM1,
                   "local:artifact-test") == QDMI_SUCCESS &&
          PCVL_QDMI_device_session_init(session.get()) == QDMI_SUCCESS &&
          PCVL_QDMI_device_session_query_device_property(
              session.get(), QDMI_DEVICE_PROPERTY_LIBRARYVERSION, 0, nullptr,
              &bytes) == QDMI_SUCCESS &&
          bytes > 1) {
        std::vector<char> version(bytes);
        if (PCVL_QDMI_device_session_query_device_property(
                session.get(), QDMI_DEVICE_PROPERTY_LIBRARYVERSION,
                version.size(), version.data(), nullptr) == QDMI_SUCCESS &&
            version.back() == '\0' &&
            std::string_view(version.data(), version.size() - 1).starts_with(
                "1.4.")) {
          result = EXIT_SUCCESS;
        }
      }
    }
  }
  return PCVL_QDMI_device_finalize() == QDMI_SUCCESS ? result : EXIT_FAILURE;
}

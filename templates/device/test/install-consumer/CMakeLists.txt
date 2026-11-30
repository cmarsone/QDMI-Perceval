cmake_minimum_required(VERSION 3.24)
project(perceval_installed_consumer LANGUAGES C CXX)

enable_testing()
find_package(qdmi-perceval 0.1 CONFIG REQUIRED)

add_executable(consumer_c consumer.c)
target_compile_features(consumer_c PRIVATE c_std_11)
target_link_libraries(consumer_c PRIVATE qdmi-perceval::qdmi-perceval)
add_test(NAME installed_c COMMAND consumer_c)

# Preserve compatibility with applications using the original exported target.
add_executable(consumer_legacy consumer.c)
target_compile_features(consumer_legacy PRIVATE c_std_11)
target_link_libraries(consumer_legacy PRIVATE qdmi-perceval)
add_test(NAME installed_legacy COMMAND consumer_legacy)

add_executable(consumer_cpp consumer.cpp)
target_compile_features(consumer_cpp PRIVATE cxx_std_20)
target_link_libraries(consumer_cpp PRIVATE qdmi-perceval::qdmi-perceval)
add_test(NAME installed_cpp COMMAND consumer_cpp)

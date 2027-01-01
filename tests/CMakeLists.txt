include(${PROJECT_SOURCE_DIR}/cmake/GoogleTest.cmake)
include(GoogleTest)

add_executable(unit_tests
  unit/crc8_test.cpp
  unit/shm_segment_test.cpp
  unit/unique_fd_test.cpp)
target_link_libraries(unit_tests PRIVATE gateway_core gateway_ipc GTest::gtest_main)
gateway_enable_warnings(unit_tests)
gtest_discover_tests(unit_tests)

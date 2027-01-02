include(${PROJECT_SOURCE_DIR}/cmake/GoogleTest.cmake)
include(GoogleTest)
find_package(Threads REQUIRED)

add_executable(unit_tests
  unit/broadcast_ring_test.cpp
  unit/can_decoder_test.cpp
  unit/can_sim_scenario_test.cpp
  unit/can_text_test.cpp
  unit/crc8_test.cpp
  unit/event_loop_test.cpp
  unit/shm_segment_test.cpp
  unit/telemetry_pipeline_test.cpp
  unit/telemetry_view_test.cpp
  unit/unique_fd_test.cpp)
target_link_libraries(unit_tests PRIVATE can_tools gateway_app GTest::gtest_main Threads::Threads)
target_include_directories(unit_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
gateway_enable_warnings(unit_tests)
gtest_discover_tests(unit_tests PROPERTIES TIMEOUT 60)

add_executable(process_tests process/ring_process_test.cpp)
target_link_libraries(process_tests PRIVATE gateway_ipc GTest::gtest_main)
target_include_directories(process_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
gateway_enable_warnings(process_tests)
gtest_discover_tests(process_tests PROPERTIES TIMEOUT 60)

# Sanitizers bring their own operator new, so it cannot be replaced there.
if(NOT ENABLE_ASAN AND NOT ENABLE_TSAN)
  add_executable(allocation_tests allocation/allocation_test.cpp)
  target_link_libraries(allocation_tests PRIVATE can_tools gateway_app GTest::gtest_main)
  target_include_directories(allocation_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  gateway_enable_warnings(allocation_tests)
  gtest_discover_tests(allocation_tests PROPERTIES TIMEOUT 60)
endif()

# These share a CAN interface, so they must not run at the same time.
add_executable(integration_tests
  integration/can_sim_test.cpp
  integration/can_socket_test.cpp
  integration/can_watch_test.cpp
  integration/monitor_test.cpp
  integration/telemetry_daemon_test.cpp)
add_dependencies(integration_tests can-sim can-telemetry-daemon can-watch diag-cli-monitor)
target_compile_definitions(integration_tests PRIVATE
  TG_MONITOR_PATH="$<TARGET_FILE:diag-cli-monitor>"
  TG_TELEMETRY_DAEMON_PATH="$<TARGET_FILE:can-telemetry-daemon>"
  TG_CAN_SIM_PATH="$<TARGET_FILE:can-sim>"
  TG_CAN_WATCH_PATH="$<TARGET_FILE:can-watch>")
target_link_libraries(integration_tests PRIVATE gateway_hal gateway_ipc GTest::gtest_main)
gateway_enable_warnings(integration_tests)
gtest_discover_tests(integration_tests PROPERTIES TIMEOUT 60 RESOURCE_LOCK can_interface LABELS integration)

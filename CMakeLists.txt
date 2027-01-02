cmake_minimum_required(VERSION 3.22)
project(telemetry_gateway VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Debug CACHE STRING "Build type" FORCE)
endif()

option(ENABLE_WERROR "Treat compiler warnings as errors" OFF)
option(ENABLE_ASAN "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(ENABLE_TSAN "Enable ThreadSanitizer" OFF)

include(cmake/Warnings.cmake)
include(cmake/Sanitizers.cmake)

add_library(gateway_core STATIC
  src/core/can_decoder.cpp
  src/core/crc8.cpp
  src/core/value_text.cpp)
target_include_directories(gateway_core PUBLIC src)
gateway_enable_warnings(gateway_core)

add_library(gateway_hal STATIC
  src/hal/can_socket.cpp
  src/hal/event_loop.cpp
  src/hal/monotonic_clock.cpp
  src/hal/timer.cpp
  src/hal/unique_fd.cpp)
target_link_libraries(gateway_hal PUBLIC gateway_core)
gateway_enable_warnings(gateway_hal)

add_library(gateway_ipc STATIC
  src/ipc/broadcast_ring_reader.cpp
  src/ipc/broadcast_ring_writer.cpp
  src/ipc/shm_segment.cpp)
target_link_libraries(gateway_ipc PUBLIC gateway_hal)
gateway_enable_warnings(gateway_ipc)

add_library(gateway_app STATIC
  src/app/monitor_text.cpp
  src/app/telemetry_daemon.cpp
  src/app/telemetry_pipeline.cpp
  src/app/telemetry_view.cpp)
target_link_libraries(gateway_app PUBLIC gateway_core gateway_hal gateway_ipc)
gateway_enable_warnings(gateway_app)

add_executable(can-telemetry-daemon src/telemetry_main.cpp)
target_link_libraries(can-telemetry-daemon PRIVATE gateway_app)
gateway_enable_warnings(can-telemetry-daemon)

add_executable(diag-cli-monitor src/monitor_main.cpp)
target_link_libraries(diag-cli-monitor PRIVATE gateway_app)
gateway_enable_warnings(diag-cli-monitor)

add_library(can_tools STATIC
  tools/can_sim_scenario.cpp
  tools/can_text.cpp)
target_include_directories(can_tools PUBLIC tools)
target_link_libraries(can_tools PUBLIC gateway_core)
gateway_enable_warnings(can_tools)

add_executable(can-sim tools/can_sim.cpp)
target_link_libraries(can-sim PRIVATE can_tools gateway_hal)
gateway_enable_warnings(can-sim)

add_executable(can-watch tools/can_watch.cpp)
target_link_libraries(can-watch PRIVATE can_tools gateway_hal)
gateway_enable_warnings(can-watch)

include(CTest)
if(BUILD_TESTING)
  add_subdirectory(tests)
endif()

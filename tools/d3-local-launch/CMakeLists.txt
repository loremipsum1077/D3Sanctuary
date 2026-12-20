cmake_minimum_required(VERSION 3.16)
if(POLICY CMP0091)
  cmake_policy(SET CMP0091 NEW)
endif()
project(d3_local_launch LANGUAGES CXX)

if(NOT WIN32)
  message(FATAL_ERROR "The local client launcher requires Windows")
endif()

add_executable(d3-local-launch d3-local-launch.cpp)
target_compile_features(d3-local-launch PRIVATE cxx_std_17)
target_link_libraries(d3-local-launch PRIVATE ws2_32 psapi)

add_library(loopback_guard SHARED loopback_guard.cpp)
target_compile_features(loopback_guard PRIVATE cxx_std_17)
target_link_libraries(loopback_guard PRIVATE ws2_32)
if(MSVC)
  set_property(TARGET loopback_guard PROPERTY MSVC_RUNTIME_LIBRARY
    "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

cmake_minimum_required(VERSION 3.16)
project(D3Sanctuary VERSION 0.1.0 LANGUAGES CXX)
add_library(simulation STATIC src/world.cpp)
target_include_directories(simulation PUBLIC src)
target_compile_features(simulation PUBLIC cxx_std_17)
add_executable(d3sanctuary src/main.cpp)
target_compile_definitions(d3sanctuary PRIVATE D3_VERSION="${PROJECT_VERSION}")
find_package(Threads REQUIRED)
target_link_libraries(d3sanctuary PRIVATE simulation Threads::Threads)
install(TARGETS d3sanctuary RUNTIME DESTINATION bin)

# Keep retail protocol types isolated from the console ABI and default build.
option(D3_PC_PROTO "Enable the private Windows PC binding generator" OFF)
if(D3_PC_PROTO)
  find_package(Python3 COMPONENTS Interpreter REQUIRED)
  add_custom_target(pc_protobuf
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/pc_protobuf.py"
    VERBATIM)
endif()

include(CTest)
set(D3_DECOMP_ROOT "" CACHE PATH "Optional local NSDiablo3Decomp checkout for the headless probe")
if(D3_DECOMP_ROOT)
  add_subdirectory(experiments/headless)
endif()
if(BUILD_TESTING)
  add_executable(world_tests tests/world.cpp)
  target_link_libraries(world_tests PRIVATE simulation)
  add_test(NAME world COMMAND world_tests)
  add_executable(guest_tests tests/guest.cpp)
  target_link_libraries(guest_tests PRIVATE simulation)
  add_test(NAME guest COMMAND guest_tests)
  find_package(Python3 COMPONENTS Interpreter REQUIRED)
  add_test(NAME management COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/management.py" $<TARGET_FILE:d3sanctuary>)
  set_tests_properties(management PROPERTIES TIMEOUT 60)
  add_test(NAME metadata COMMAND "${Python3_EXECUTABLE}" -m unittest discover
    -s "${CMAKE_CURRENT_SOURCE_DIR}/tools")
endif()

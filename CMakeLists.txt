cmake_minimum_required(VERSION 3.16)
project(D3Sanctuary VERSION 0.1.0 LANGUAGES CXX)
add_library(simulation STATIC src/world.cpp)
target_include_directories(simulation PUBLIC src)
target_compile_features(simulation PUBLIC cxx_std_17)
add_executable(d3sanctuary src/main.cpp)
target_compile_definitions(d3sanctuary PRIVATE D3_VERSION="${PROJECT_VERSION}")
find_package(Threads REQUIRED)
target_link_libraries(d3sanctuary PRIVATE simulation Threads::Threads)
add_executable(d3_loopback src/loopback.cpp)
target_link_libraries(d3_loopback PRIVATE simulation)
if(WIN32)
  target_link_libraries(d3_loopback PRIVATE ws2_32)
endif()
install(TARGETS d3sanctuary RUNTIME DESTINATION bin)
install(TARGETS d3_loopback RUNTIME DESTINATION bin)

# Keep retail protocol types isolated from the console ABI and default build.
option(D3_PC_PROTO "Enable the private Windows PC binding generator" OFF)
if(D3_PC_PROTO)
  find_package(Python3 COMPONENTS Interpreter REQUIRED)
  add_custom_target(pc_protobuf
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/pc_protobuf.py"
    VERBATIM)
endif()

# Optional self-contained data service. A native-only build keeps the
# lightweight simulation and legacy D3P1 support.
set(D3_DOTNET "" CACHE FILEPATH "Path to dotnet (SDK 10+) to bundle the data service")
option(D3_DATA_NO_RESTORE "Use restored data service dependencies" OFF)
if(D3_DOTNET)
  set(data_options)
  if(D3_DATA_NO_RESTORE)
    list(APPEND data_options --no-restore)
  endif()
  add_custom_target(sanctuary_data ALL
    COMMAND "${D3_DOTNET}" publish "${CMAKE_CURRENT_SOURCE_DIR}/src/DataTool/DataTool.csproj"
            -c Release -m:1 -p:UseSharedCompilation=false ${data_options}
            -o "${CMAKE_CURRENT_BINARY_DIR}/data"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "${CMAKE_CURRENT_BINARY_DIR}/data/d3data${CMAKE_EXECUTABLE_SUFFIX}"
            "$<TARGET_FILE_DIR:d3sanctuary>/d3data${CMAKE_EXECUTABLE_SUFFIX}"
    DEPENDS d3sanctuary VERBATIM)
  install(PROGRAMS "${CMAKE_CURRENT_BINARY_DIR}/data/d3data${CMAKE_EXECUTABLE_SUFFIX}" DESTINATION bin)
endif()
include(CTest)
set(D3_DECOMP_ROOT "" CACHE PATH "Optional local NSDiablo3Decomp checkout for the headless probe")
if(D3_DECOMP_ROOT)
  add_subdirectory(experiments/headless)
endif()
if(BUILD_TESTING)
  add_executable(definition_tests tests/definitions.cpp)
  target_link_libraries(definition_tests PRIVATE simulation Threads::Threads)
  add_test(NAME definitions COMMAND definition_tests)
  add_executable(world_tests tests/world.cpp)
  target_link_libraries(world_tests PRIVATE simulation)
  add_test(NAME world COMMAND world_tests)
  add_executable(guest_tests tests/guest.cpp)
  target_link_libraries(guest_tests PRIVATE simulation)
  add_test(NAME guest COMMAND guest_tests)
  add_executable(handoff_tests tests/handoff.cpp)
  target_link_libraries(handoff_tests PRIVATE simulation)
  add_test(NAME handoff COMMAND handoff_tests)
  find_package(Python3 COMPONENTS Interpreter REQUIRED)
  add_test(NAME management COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/management.py" $<TARGET_FILE:d3sanctuary>)
  set_tests_properties(management PROPERTIES TIMEOUT 60)
  add_test(NAME loopback COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/loopback.py" $<TARGET_FILE:d3_loopback>)
  set_tests_properties(loopback PROPERTIES TIMEOUT 30)
  add_test(NAME metadata COMMAND "${Python3_EXECUTABLE}" -m unittest discover
    -s "${CMAKE_CURRENT_SOURCE_DIR}/tools")
endif()

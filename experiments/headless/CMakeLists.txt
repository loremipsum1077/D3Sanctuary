set(decomp_src "${D3_DECOMP_ROOT}/src")
set(server "${decomp_src}/X/Server")
if(NOT EXISTS "${server}/System/EncounterTypes.cpp")
  message(FATAL_ERROR "D3_DECOMP_ROOT must point to the root of NSDiablo3Decomp")
endif()

# Never install or link recovered objects into the standalone CLI.
add_executable(d3_headless_probe
  probe.cpp
  "${server}/System/EncounterTypes.cpp"
  "${server}/Network/SNetwork.cpp")
target_link_libraries(d3_headless_probe PRIVATE simulation)
target_include_directories(d3_headless_probe PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/adapter" "${decomp_src}")
if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
  target_compile_options(d3_headless_probe PRIVATE "/FI${CMAKE_CURRENT_SOURCE_DIR}/msvc.hpp")
endif()
if(BUILD_TESTING)
  add_test(NAME headless_probe COMMAND d3_headless_probe)
  set_tests_properties(headless_probe PROPERTIES TIMEOUT 10)
endif()

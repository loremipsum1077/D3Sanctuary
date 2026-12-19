cmake_minimum_required(VERSION 3.18)
if(CMAKE_CURRENT_BINARY_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  message(FATAL_ERROR "Use a separate private build directory for the headless probe.")
endif()
set(decomp_src "${D3_DECOMP_ROOT}/src")
set(server "${decomp_src}/X/Server")
if(NOT EXISTS "${server}/System/EncounterTypes.cpp")
  message(FATAL_ERROR "D3_DECOMP_ROOT must point to the root of NSDiablo3Decomp")
endif()

# Redirect only the console-facing includes. Quoted relative includes in
# Timers.cpp take precedence over include directories on MSVC.
set(timer_source "${server}/Timers.cpp")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${timer_source}")
file(READ "${timer_source}" timer_body)
foreach(header IN ITEMS ../Common/ActorCommonData.h ../Common/Game.h
    ../Common/GameCommonData.h Actors/Actors.h SGame.h SGameManager.h)
  string(FIND "${timer_body}" "#include \"${header}\"" header_offset)
  if(header_offset EQUAL -1)
    message(FATAL_ERROR "Unexpected Timers.cpp include layout. Review ${header} before building.")
  endif()
  string(REPLACE "#include \"${header}\"" "#include \"timer_host.hpp\"" timer_body "${timer_body}")
endforeach()
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/Timers.host.cpp"
  CONTENT "@timer_body@" @ONLY)

find_package(Python3 COMPONENTS Interpreter REQUIRED)
set(queue_inputs
  "${CMAKE_CURRENT_SOURCE_DIR}/prepare_queue.py"
  "${server}/SGame.cpp" "${server}/SGame.h"
  "${server}/Actors/Actors.cpp" "${decomp_src}/X/Common/ActorCommonData.h"
  "${server}/Powers/PowerAPI.cpp" "${decomp_src}/X/Common/ActorCommonData.cpp"
  "${server}/Powers/PowerAPI.h" "${server}/Powers/PowerHelper.cpp"
  "${server}/Powers/Powers.cpp" "${server}/ActorIsAffected.cpp"
  "${decomp_src}/X/Common/Powers/PowersStruct.h"
  "${decomp_src}/X/Common/ActorAttributes.cpp"
  "${decomp_src}/X/Common/BBE.h" "${decomp_src}/X/Common/BBE.cpp"
  "${decomp_src}/X/Common/BBEUtil.cpp" "${decomp_src}/X/Common/Definitions/GameBalanceDefinition.cpp"
  "${decomp_src}/X/Common/Attributes/FastAttributeDefs.inc"
  "${decomp_src}/X/Common/Attributes/FastAttribute.cpp")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${queue_inputs})
execute_process(COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/prepare_queue.py"
  "${decomp_src}/X" "${CMAKE_CURRENT_BINARY_DIR}" RESULT_VARIABLE queue_result)
if(NOT queue_result EQUAL 0)
  message(FATAL_ERROR "Cannot prepare reviewed hybrid sources. See docs/HYBRID.md.")
endif()

# Never install or link recovered objects into the standalone CLI.
add_library(headless_timers STATIC
  "${decomp_src}/X/Sigma/Math/MathGeneral.cpp"
  attribute_host.cpp
  vitals.cpp
  actor_host.cpp
  timer_host.cpp
  host_heap.cpp
  "${CMAKE_CURRENT_BINARY_DIR}/Timers.host.cpp"
  "${decomp_src}/X/Sigma/DataStructures/DataArraysTemplated.cpp")
target_compile_features(headless_timers PUBLIC cxx_std_17)
target_compile_features(headless_timers PRIVATE cxx_std_20)
target_include_directories(headless_timers PUBLIC
  "${decomp_src}/X/Common/Attributes"
  "${CMAKE_CURRENT_BINARY_DIR}"
  "${CMAKE_CURRENT_SOURCE_DIR}/adapter" "${decomp_src}" "${server}" "${CMAKE_CURRENT_SOURCE_DIR}")
if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
  target_compile_options(headless_timers PUBLIC "/FI${CMAKE_CURRENT_SOURCE_DIR}/msvc.hpp")
endif()
add_executable(d3_headless_probe probe.cpp
  "${server}/System/EncounterTypes.cpp"
  "${server}/Network/SNetwork.cpp")
target_link_libraries(d3_headless_probe PRIVATE simulation headless_timers)
if(BUILD_TESTING)
  add_executable(combat_tests combat_tests.cpp)
  target_link_libraries(combat_tests PRIVATE headless_timers)
  add_test(NAME recovered_combat COMMAND combat_tests)
  set_tests_properties(recovered_combat PROPERTIES TIMEOUT 10)
  add_executable(vitals_tests vitals_tests.cpp)
  target_link_libraries(vitals_tests PRIVATE headless_timers)
  add_test(NAME recovered_vitals COMMAND vitals_tests)
  add_executable(attribute_tests attribute_tests.cpp)
  target_link_libraries(attribute_tests PRIVATE headless_timers)
  add_test(NAME recovered_attributes COMMAND attribute_tests)
  add_executable(actor_tests actor_tests.cpp)
  target_link_libraries(actor_tests PRIVATE headless_timers)
  add_test(NAME recovered_queue COMMAND actor_tests)
  add_executable(timer_tests timer_tests.cpp)
  target_link_libraries(timer_tests PRIVATE headless_timers)
  add_test(NAME recovered_timers COMMAND timer_tests)
  add_test(NAME headless_probe COMMAND d3_headless_probe)
  set_tests_properties(headless_probe recovered_timers recovered_queue recovered_attributes recovered_vitals
    PROPERTIES TIMEOUT 10)
endif()

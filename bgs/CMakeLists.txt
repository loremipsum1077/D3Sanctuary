# Battle.net "bgs" transport for the PC client. Kept as its own small project so
# it builds independently; wire it into the root build once the surrounding
# server work settles.
#
#   cmake -S . -B build && cmake --build build && ctest --test-dir build
cmake_minimum_required(VERSION 3.20)
project(bgs_transport LANGUAGES CXX)

include(../cmake/SanctuaryStorage.cmake)
add_executable(bgs_server bgs_server.cpp)
target_compile_features(bgs_server PUBLIC cxx_std_17)
find_package(Threads REQUIRED)
target_link_libraries(bgs_server PRIVATE sanctuary_storage Threads::Threads)
if(WIN32)
  target_link_libraries(bgs_server PRIVATE ws2_32)
endif()

include(CTest)
if(BUILD_TESTING)
  add_executable(bgs_tests test_bgs.cpp)
  target_compile_features(bgs_tests PUBLIC cxx_std_17)
  target_link_libraries(bgs_tests PRIVATE sanctuary_storage)
  add_test(NAME bgs COMMAND bgs_tests)

  # Drives the real TLS -> WebSocket -> Connect path with a synthetic client.
  # Skips itself if openssl is unavailable to make a test certificate.
  find_package(Python3 COMPONENTS Interpreter)
  if(Python3_FOUND)
    add_test(NAME bgs_resources COMMAND "${Python3_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/test_resources.py" $<TARGET_FILE:bgs_server>)
    add_test(NAME bgs_tls COMMAND "${Python3_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/test_tls_front.py" $<TARGET_FILE:bgs_server>)
    set_tests_properties(bgs_tls PROPERTIES TIMEOUT 40)
  endif()
endif()

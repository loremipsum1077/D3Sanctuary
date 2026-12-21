# The sanctuary_storage library: SQLite (see FetchSqlite.cmake) and the SQL files of the sql folder,
# built into sql_files.hpp. Include this file from any project that opens the
# saves (the management CLI, the login server). The full-link game server
# builds the same pieces in game/link_full.py.
include_guard(GLOBAL)
get_filename_component(SANCTUARY_ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
enable_language(C)
include("${CMAKE_CURRENT_LIST_DIR}/FetchSqlite.cmake")

file(GLOB_RECURSE SANCTUARY_SQL_FILES CONFIGURE_DEPENDS "${SANCTUARY_ROOT}/sql/*.sql")
set(SANCTUARY_SQL_HEADER "${CMAKE_BINARY_DIR}/generated/sql_files.hpp")
add_custom_command(
  OUTPUT "${SANCTUARY_SQL_HEADER}"
  COMMAND "${CMAKE_COMMAND}" "-DSQL_DIR=${SANCTUARY_ROOT}/sql" "-DOUTPUT=${SANCTUARY_SQL_HEADER}"
          -P "${SANCTUARY_ROOT}/cmake/EmbedSql.cmake"
  DEPENDS ${SANCTUARY_SQL_FILES} "${SANCTUARY_ROOT}/cmake/EmbedSql.cmake"
  COMMENT "Embedding the SQL files"
  VERBATIM)

add_library(sanctuary_storage STATIC
  "${SANCTUARY_SQLITE_SOURCE_DIR}/sqlite3.c"
  "${SANCTUARY_SQL_HEADER}")
target_include_directories(sanctuary_storage PUBLIC
  "${SANCTUARY_SQLITE_SOURCE_DIR}"
  "${CMAKE_BINARY_DIR}/generated"
  "${SANCTUARY_ROOT}/src")
# Keep these in step with SQLITE_DEFINES in game/link_full.py.
target_compile_definitions(sanctuary_storage PRIVATE
  SQLITE_DQS=0 SQLITE_OMIT_LOAD_EXTENSION SQLITE_OMIT_DEPRECATED SQLITE_THREADSAFE=1
  SQLITE_DEFAULT_MEMSTATUS=0 SQLITE_LIKE_DOESNT_MATCH_BLOBS)
if(MSVC)
  set_source_files_properties("${SANCTUARY_SQLITE_SOURCE_DIR}/sqlite3.c" PROPERTIES COMPILE_OPTIONS "/w")
else()
  set_source_files_properties("${SANCTUARY_SQLITE_SOURCE_DIR}/sqlite3.c" PROPERTIES COMPILE_OPTIONS "-w")
endif()
target_compile_features(sanctuary_storage PUBLIC cxx_std_17)
find_package(Threads REQUIRED)
target_link_libraries(sanctuary_storage PUBLIC Threads::Threads ${CMAKE_DL_LIBS})
if(WIN32)
  # Account passwords take their salt from the system's random source (src/storage/password.hpp).
  target_link_libraries(sanctuary_storage PUBLIC bcrypt)
endif()

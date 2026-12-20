# SQLite is downloaded from sqlite.org when the project is configured, checked
# against a pinned SHA3-256 and kept in the build folder. It is never copied into
# the repository. Builders without internet access can point
# SANCTUARY_SQLITE_DIR at a folder that holds sqlite3.c and sqlite3.h of the same
# release.
#
# In a CMake project:  include(cmake/FetchSqlite.cmake), then use SANCTUARY_SQLITE_SOURCE_DIR.
# From a script:       cmake -DDEST=<folder> -P cmake/FetchSqlite.cmake
#                      (prints the folder that holds sqlite3.c)
set(SANCTUARY_SQLITE_VERSION 3.55.0)
set(SANCTUARY_SQLITE_URL "https://www.sqlite.org/2026/sqlite-amalgamation-3550000.zip")
set(SANCTUARY_SQLITE_SHA3_256 "d1ae05ff834bde94ce8d795034d3727ea12fae09711b96703539ba580b824214")

function(sanctuary_fetch_sqlite dest result)
  set(folder "${dest}/sqlite-amalgamation-3550000")
  set(stamp "${folder}/.sha3-256")
  if(EXISTS "${folder}/sqlite3.c" AND EXISTS "${stamp}")
    file(READ "${stamp}" recorded)
    if(recorded STREQUAL SANCTUARY_SQLITE_SHA3_256)
      set(${result} "${folder}" PARENT_SCOPE)
      return()
    endif()
  endif()
  set(archive "${dest}/sqlite-amalgamation-3550000.zip")
  file(MAKE_DIRECTORY "${dest}")
  file(DOWNLOAD "${SANCTUARY_SQLITE_URL}" "${archive}"
       EXPECTED_HASH "SHA3_256=${SANCTUARY_SQLITE_SHA3_256}"
       TLS_VERIFY ON STATUS status)
  list(GET status 0 code)
  if(NOT code EQUAL 0)
    file(REMOVE "${archive}")
    list(GET status 1 message)
    message(FATAL_ERROR "Could not download SQLite ${SANCTUARY_SQLITE_VERSION} from "
                        "${SANCTUARY_SQLITE_URL}: ${message}. Without internet access, set "
                        "SANCTUARY_SQLITE_DIR to a folder with sqlite3.c and sqlite3.h.")
  endif()
  file(REMOVE_RECURSE "${folder}")
  file(ARCHIVE_EXTRACT INPUT "${archive}" DESTINATION "${dest}")
  if(NOT EXISTS "${folder}/sqlite3.c" OR NOT EXISTS "${folder}/sqlite3.h")
    message(FATAL_ERROR "The SQLite download does not hold sqlite3.c and sqlite3.h")
  endif()
  file(WRITE "${stamp}" "${SANCTUARY_SQLITE_SHA3_256}")
  file(REMOVE "${archive}")
  set(${result} "${folder}" PARENT_SCOPE)
endfunction()

if(CMAKE_SCRIPT_MODE_FILE)
  if(NOT DEST)
    message(FATAL_ERROR "Set DEST to the folder for the download")
  endif()
  sanctuary_fetch_sqlite("${DEST}" folder)
  message("${folder}")
else()
  set(SANCTUARY_SQLITE_DIR "" CACHE PATH "Optional folder with sqlite3.c and sqlite3.h, instead of a download")
  if(SANCTUARY_SQLITE_DIR)
    if(NOT EXISTS "${SANCTUARY_SQLITE_DIR}/sqlite3.c" OR NOT EXISTS "${SANCTUARY_SQLITE_DIR}/sqlite3.h")
      message(FATAL_ERROR "SANCTUARY_SQLITE_DIR has no sqlite3.c and sqlite3.h")
    endif()
    set(SANCTUARY_SQLITE_SOURCE_DIR "${SANCTUARY_SQLITE_DIR}")
  else()
    sanctuary_fetch_sqlite("${CMAKE_BINARY_DIR}/_deps" SANCTUARY_SQLITE_SOURCE_DIR)
  endif()
endif()

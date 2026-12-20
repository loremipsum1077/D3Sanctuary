# Writes every SQL file below SQL_DIR into one C++ header, so the servers need no
# sql folder at run time. Used by CMake and by the full-link build script:
#
#   cmake -DSQL_DIR=<repository>/sql -DOUTPUT=<header> -P cmake/EmbedSql.cmake
#
# Order for each database: base/<db>, then updates/<db>, then updates/pending_<db>,
# each by file name. Hashes are SHA-1 of the text with LF line ends.
if(NOT SQL_DIR OR NOT OUTPUT)
  message(FATAL_ERROR "Set SQL_DIR and OUTPUT")
endif()
file(GLOB databases LIST_DIRECTORIES true RELATIVE "${SQL_DIR}/base" "${SQL_DIR}/base/*")
list(SORT databases)
set(body "")
set(count 0)
foreach(database IN LISTS databases)
  if(NOT IS_DIRECTORY "${SQL_DIR}/base/${database}")
    continue()
  endif()
  if(NOT database MATCHES "^[a-z_]+$")
    message(FATAL_ERROR "Invalid database folder name: ${database}")
  endif()
  foreach(pair "base/${database}=BASE" "updates/${database}=UPDATE" "updates/pending_${database}=PENDING")
    string(REPLACE "=" ";" pair "${pair}")
    list(GET pair 0 folder)
    list(GET pair 1 state)
    file(GLOB files RELATIVE "${SQL_DIR}/${folder}" "${SQL_DIR}/${folder}/*.sql")
    list(SORT files)
    foreach(name IN LISTS files)
      if(NOT name MATCHES "^[A-Za-z0-9_.-]+$")
        message(FATAL_ERROR "Invalid SQL file name: ${folder}/${name}")
      endif()
      file(READ "${SQL_DIR}/${folder}/${name}" text)
      string(REPLACE "\r\n" "\n" text "${text}")
      string(STRIP "${text}" stripped)
      if(stripped STREQUAL "")
        message(FATAL_ERROR "Empty SQL file: ${folder}/${name}")
      endif()
      string(FIND "${text}" ")sql\"" clash)
      if(NOT clash EQUAL -1)
        message(FATAL_ERROR "${folder}/${name} contains the text )sql\"")
      endif()
      string(SHA1 hash "${text}")
      string(APPEND body "    {\"${database}\", \"${folder}/${name}\", \"${state}\", \"${hash}\",\n")
      # Compilers limit the length of one string literal, so write short pieces.
      string(LENGTH "${text}" length)
      set(offset 0)
      while(offset LESS length)
        string(SUBSTRING "${text}" ${offset} 4000 piece)
        string(APPEND body "     R\"sql(${piece})sql\"\n")
        math(EXPR offset "${offset} + 4000")
      endwhile()
      string(APPEND body "    },\n")
      math(EXPR count "${count} + 1")
    endforeach()
  endforeach()
endforeach()
if(count EQUAL 0)
  message(FATAL_ERROR "No SQL files below ${SQL_DIR}")
endif()
set(header "// Generated from the sql folder by cmake/EmbedSql.cmake. Do not edit.
#pragma once
namespace sanctuary::storage {
struct SqlFile {
    const char* database;
    const char* name;
    const char* state;
    const char* hash;
    const char* text;
};
inline constexpr SqlFile sql_files[] = {
${body}};
}  // namespace sanctuary::storage
")
if(EXISTS "${OUTPUT}")
  file(READ "${OUTPUT}" previous)
  if(previous STREQUAL header)
    return()
  endif()
endif()
file(WRITE "${OUTPUT}" "${header}")

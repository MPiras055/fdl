cmake_minimum_required(VERSION 3.24)
# The one place the version lives (release tags are checked against it: see docs/RELEASING.md).
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" FDL_VERSION_STRING LIMIT_COUNT 1)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION")
string(REGEX MATCH "^[0-9]+\\.[0-9]+\\.[0-9]+" FDL_VERSION_NUMERIC "${FDL_VERSION_STRING}")  # "1.2.3-rc.1" -> 1.2.3 (project() takes numbers only)
if(NOT FDL_VERSION_NUMERIC)
  message(FATAL_ERROR "VERSION must look like 1.2.3 or 1.2.3-rc.1, not '${FDL_VERSION_STRING}'")
endif()
project(fdl VERSION ${FDL_VERSION_NUMERIC} LANGUAGES CXX)
add_compile_definitions(FDL_VERSION="${FDL_VERSION_STRING}")  # the full string, pre-release suffix included


if(WIN32)
  add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)  # <windows.h> must not define min()/max() macros
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)  # for clangd & co.: symlink build/compile_commands.json to the root
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

option(FDL_BUILD_GUI "Build the Qt6 GUI and native-messaging host" ON)
option(FDL_BUILD_TESTS "Build tests" ON)

include(FetchContent)

find_package(CURL REQUIRED)
find_package(OpenSSL REQUIRED)  # AES-128 for encrypted HLS
find_package(SQLite3 REQUIRED)
find_package(LibArchive 3.3 REQUIRED)
find_package(Threads REQUIRED)

find_package(nlohmann_json 3.10 QUIET)
if(NOT nlohmann_json_FOUND)
  FetchContent_Declare(json URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz)
  FetchContent_MakeAvailable(json)
endif()

add_subdirectory(core)
add_subdirectory(cli)

if(FDL_BUILD_GUI)
  find_package(Qt6 6.2 COMPONENTS Widgets Network)
  if(Qt6_FOUND)
    add_subdirectory(service)
    add_subdirectory(daemon)
    add_subdirectory(gui)
    add_subdirectory(host)
  else()
    message(WARNING "Qt6 not found: skipping GUI and native host")
  endif()
endif()

if(FDL_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()

# unit/: Catch2 tests of fdl_core; integration/: fdl-cli and the whole GUI chain against
# support/server.py; bench/: performance measurements (run by hand, not by ctest).
find_package(Catch2 3 QUIET)
if(NOT Catch2_FOUND)
  FetchContent_Declare(Catch2 GIT_REPOSITORY https://github.com/catchorg/Catch2.git GIT_TAG v3.7.1)
  FetchContent_MakeAvailable(Catch2)
endif()

add_executable(fdl_tests unit/test_core.cpp)
target_link_libraries(fdl_tests PRIVATE fdl_core LibArchive::LibArchive SQLite::SQLite3 Catch2::Catch2WithMain)
add_test(NAME unit COMMAND fdl_tests)

find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND)
  add_test(NAME integration
           COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/integration/integration.py $<TARGET_FILE:fdl-cli>)
  set_tests_properties(integration PROPERTIES TIMEOUT 600)
endif()

if(Python3_FOUND AND TARGET fdl-daemon)
  add_test(NAME daemon_e2e
           COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/integration/daemon_e2e.py ${PROJECT_BINARY_DIR})
  set_tests_properties(daemon_e2e PROPERTIES TIMEOUT 300)
endif()

find_program(FFMPEG ffmpeg)
find_program(FFPROBE ffprobe)
if(Python3_FOUND AND TARGET fdl-daemon AND FFMPEG AND FFPROBE)
  add_test(NAME media_e2e
           COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/integration/media_e2e.py ${PROJECT_BINARY_DIR})
  set_tests_properties(media_e2e PROPERTIES TIMEOUT 300)
endif()

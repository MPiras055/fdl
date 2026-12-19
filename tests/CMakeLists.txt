# unit/: Catch2 tests of fdl_core; integration/: fdl-cli and the whole GUI chain against
# support/server.py; bench/: performance measurements (run by hand, not by ctest).
find_package(Catch2 3 QUIET)
if(NOT Catch2_FOUND)
  FetchContent_Declare(Catch2 GIT_REPOSITORY https://github.com/catchorg/Catch2.git GIT_TAG v3.7.1)
  FetchContent_MakeAvailable(Catch2)
endif()

add_executable(fdl_tests unit/test_core.cpp)
target_link_libraries(fdl_tests PRIVATE fdl_core OpenSSL::Crypto LibArchive::LibArchive SQLite::SQLite3 Catch2::Catch2WithMain)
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

if(TARGET fdl_service AND FDL_HAVE_TORRENT)
  add_executable(torrent_e2e torrent/torrent_e2e.cpp)
  target_link_libraries(torrent_e2e PRIVATE fdl_service)
  add_test(NAME torrent_e2e COMMAND torrent_e2e)
  set_tests_properties(torrent_e2e PROPERTIES TIMEOUT 300)
endif()

if(Python3_FOUND)
  add_test(NAME hls_eta COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/integration/hls_eta.py $<TARGET_FILE:fdl-cli>)
  set_tests_properties(hls_eta PROPERTIES TIMEOUT 120)
endif()

if(Python3_FOUND)
  add_test(NAME hls_split COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/integration/hls_split.py $<TARGET_FILE:fdl-cli>)
  set_tests_properties(hls_split PROPERTIES TIMEOUT 300)
endif()

if(Python3_FOUND)
  add_test(NAME throttle COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_CURRENT_SOURCE_DIR}/integration/throttle.py $<TARGET_FILE:fdl-cli>)
  set_tests_properties(throttle PROPERTIES TIMEOUT 300)
endif()

if(TARGET fdl_service AND NOT WIN32)
  add_executable(updater_e2e update/updater_e2e.cpp)
  target_link_libraries(updater_e2e PRIVATE fdl_service OpenSSL::Crypto)
  add_test(NAME updater_e2e COMMAND updater_e2e)
  set_tests_properties(updater_e2e PROPERTIES TIMEOUT 120)
endif()

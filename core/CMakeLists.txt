# fdl_core: the download engine and everything it needs (no Qt).
# Headers: include/fdl/<module>/, sources: src/<module>/ (same module names).
add_library(fdl_core STATIC
  src/engine/Engine.cpp
  src/engine/HlsTransfer.cpp
  src/engine/HlsSplit.cpp
  src/engine/Limiter.cpp
  src/engine/Placement.cpp
  src/engine/PostProcess.cpp
  src/engine/Reporter.cpp
  src/engine/RequestPool.cpp
  src/engine/ResumeStore.cpp
  src/engine/RetryPolicy.cpp
  src/engine/Scheduler.cpp
  src/engine/SegmentedTransfer.cpp
  src/engine/Task.cpp
  src/engine/Transfers.cpp
  src/engine/WorkerPool.cpp
  src/io/IoQueue.cpp
  src/media/Cookies.cpp
  src/media/Media.cpp
  src/media/MediaLookup.cpp
  src/model/Download.cpp
  src/model/ErrorText.cpp
  src/model/Habits.cpp
  src/model/Schedule.cpp
  src/model/Segment.cpp
  src/model/Settings.cpp
  src/net/Hls.cpp
  src/net/Http.cpp
  src/net/Probe.cpp
  src/net/Url.cpp
  src/storage/Store.cpp
  src/update/Release.cpp
  src/util/Checksum.cpp
  src/util/Extract.cpp
  src/util/Leftovers.cpp
)
# Platform code: interfaces in include/fdl/platform/, one implementation per OS family in
# src/platform/<family>/. Only the target's files are compiled - no #ifdefs elsewhere.
if(WIN32)
  target_sources(fdl_core PRIVATE src/platform/win32/File.cpp src/platform/win32/Time.cpp src/platform/win32/Paths.cpp
                                  src/platform/win32/Thread.cpp src/platform/win32/Process.cpp src/platform/win32/TempFile.cpp)
elseif(APPLE)
  target_sources(fdl_core PRIVATE src/platform/posix/File.cpp src/platform/posix/Time.cpp
                                  src/platform/macos/Paths.cpp src/platform/macos/FileAlloc.cpp src/platform/macos/Thread.cpp
                                  src/platform/posix/Process.cpp src/platform/posix/TempFile.cpp)
else()
  target_sources(fdl_core PRIVATE src/platform/posix/File.cpp src/platform/posix/Time.cpp
                                  src/platform/linux/Paths.cpp src/platform/linux/FileAlloc.cpp src/platform/linux/Thread.cpp
                                  src/platform/posix/Process.cpp src/platform/posix/TempFile.cpp)
endif()
target_include_directories(fdl_core PUBLIC include)
target_link_libraries(fdl_core
  PUBLIC nlohmann_json::nlohmann_json
  PRIVATE CURL::libcurl OpenSSL::Crypto SQLite::SQLite3 LibArchive::LibArchive Threads::Threads)
target_compile_options(fdl_core PRIVATE
  $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra>
  $<$<CXX_COMPILER_ID:MSVC>:/W4 /utf-8>)
if(WIN32)
  target_compile_definitions(fdl_core PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
endif()

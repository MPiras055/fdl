# fdl_service: everything the application does that is not drawing windows: the engine, the
# database, yt-dlp / media jobs, smart-download decisions and the local-socket server that the
# browser host and the window talk to. Qt Core + Network only, so fdl-daemon runs without a
# display. Headers in include/fdl/service/<module>/, sources in src/<module>/.
set(CMAKE_AUTOMOC ON)
set(H include/fdl/service)
add_library(fdl_service STATIC
  src/media/MediaJob.cpp        ${H}/media/MediaJob.hpp
  src/media/MediaResolver.cpp   ${H}/media/MediaResolver.hpp
  src/media/YtdlpJob.cpp        ${H}/media/YtdlpJob.hpp
  src/media/Cookies.cpp         ${H}/media/Cookies.hpp
                                ${H}/media/ExternalJob.hpp ${H}/media/Languages.hpp
  src/Protocol.cpp ${H}/Protocol.hpp ${H}/Row.hpp
  src/Service.cpp  ${H}/Service.hpp
  src/Server.cpp   ${H}/Server.hpp ${H}/Ipc.hpp
  ${H}/platform/ProcessGroup.hpp ${H}/platform/QuitOnSignal.hpp ${H}/platform/Notify.hpp
)
# Platform code: interfaces in include/fdl/service/platform/, implementations per OS family.
if(WIN32)
  target_sources(fdl_service PRIVATE src/platform/win32/ProcessGroup.cpp src/platform/win32/QuitOnSignal.cpp src/platform/win32/Notify.cpp)
else()
  target_sources(fdl_service PRIVATE src/platform/posix/ProcessGroup.cpp src/platform/posix/QuitOnSignal.cpp
                                     ${H}/platform/posix/ProcessGroupExtras.hpp
                                     $<IF:$<BOOL:${APPLE}>,src/platform/macos/ProcessGroupExtras.cpp,src/platform/linux/ProcessGroupExtras.cpp>
                                     $<IF:$<BOOL:${APPLE}>,src/platform/macos/Notify.cpp,src/platform/linux/Notify.cpp>)
endif()
target_include_directories(fdl_service PUBLIC include)
target_compile_definitions(fdl_service PRIVATE FDL_EXE_SUFFIX="${CMAKE_EXECUTABLE_SUFFIX}")
target_link_libraries(fdl_service PUBLIC fdl_core Qt6::Core Qt6::Network)

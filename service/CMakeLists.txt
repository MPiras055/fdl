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
  src/update/Updater.cpp        ${H}/update/Updater.hpp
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
if(WIN32)
  target_link_libraries(fdl_service PUBLIC shell32)  # ShellExecuteW (Notify.cpp)
endif()
# BitTorrent (libtorrent-rasterbar; Fedora: rb_libtorrent-devel). Without it fdl builds and runs, but
# magnet links and .torrent files are refused with a message.
find_package(LibtorrentRasterbar CONFIG QUIET)
if(LibtorrentRasterbar_FOUND)
  target_sources(fdl_service PRIVATE src/torrent/TorrentJob.cpp ${H}/torrent/TorrentJob.hpp)
  target_link_libraries(fdl_service PUBLIC LibtorrentRasterbar::torrent-rasterbar)
  target_compile_definitions(fdl_service PUBLIC FDL_HAVE_TORRENT=1)
  set(FDL_HAVE_TORRENT ON PARENT_SCOPE)
endif()

# Self-update (docs/RELEASING.md): the GitHub repository releases come from, and the public half
# of the Ed25519 key that signs them. Without a key fdl still announces new releases but never
# installs one by itself. Generate the pair with packaging/release/gen-signing-key.sh.
set(FDL_UPDATE_REPO "MPiras55/fdl" CACHE STRING "GitHub owner/repo that publishes fdl releases")
set(FDL_UPDATE_PUBKEY "" CACHE STRING "Ed25519 release public key (64 hex digits)")
if(NOT FDL_UPDATE_PUBKEY AND EXISTS "${PROJECT_SOURCE_DIR}/packaging/update-pubkey.txt")
  file(STRINGS "${PROJECT_SOURCE_DIR}/packaging/update-pubkey.txt" FDL_UPDATE_PUBKEY LIMIT_COUNT 1)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/packaging/update-pubkey.txt")
endif()
target_compile_definitions(fdl_service PRIVATE FDL_UPDATE_REPO="${FDL_UPDATE_REPO}" FDL_UPDATE_PUBKEY="${FDL_UPDATE_PUBKEY}")

# fdl-gui: the Qt application. Headers in include/fdl/gui/<module>/, sources in
# src/<module>/. Headers are listed too, so AUTOMOC finds the Q_OBJECT classes.
set(CMAKE_AUTOMOC ON)
set(H include/fdl/gui)
add_executable(fdl-gui WIN32 MACOSX_BUNDLE
  src/app/main.cpp
  src/app/MainWindow.cpp             ${H}/app/MainWindow.hpp
  src/app/DownloadModel.cpp          ${H}/app/DownloadModel.hpp
  src/app/ClipboardWatcher.cpp       ${H}/app/ClipboardWatcher.hpp
                                     ${H}/app/Format.hpp ${H}/app/Ipc.hpp
  src/dialogs/AddDownloadDialog.cpp  ${H}/dialogs/AddDownloadDialog.hpp
  src/dialogs/CleanupDialog.cpp      ${H}/dialogs/CleanupDialog.hpp
  src/dialogs/MediaDownloadDialog.cpp  ${H}/dialogs/MediaDownloadDialog.hpp
  src/dialogs/ProgressDialog.cpp     ${H}/dialogs/ProgressDialog.hpp
  src/dialogs/SettingsDialog.cpp     ${H}/dialogs/SettingsDialog.hpp
  src/ui/Theme.cpp                   ${H}/ui/Theme.hpp
  src/ui/FolderPicker.cpp            ${H}/ui/FolderPicker.hpp
  src/media/MediaJob.cpp             ${H}/media/MediaJob.hpp
  src/media/MediaResolver.cpp        ${H}/media/MediaResolver.hpp
  src/media/YtdlpJob.cpp             ${H}/media/YtdlpJob.hpp
  src/media/Cookies.cpp              ${H}/media/Cookies.hpp
                                     ${H}/media/ExternalJob.hpp ${H}/media/Languages.hpp
  ${H}/platform/ProcessGroup.hpp ${H}/platform/QuitOnSignal.hpp
)
# Platform code: interfaces in include/fdl/gui/platform/, implementations per OS family.
if(WIN32)
  target_sources(fdl-gui PRIVATE src/platform/win32/ProcessGroup.cpp src/platform/win32/QuitOnSignal.cpp)
else()
  target_sources(fdl-gui PRIVATE src/platform/posix/ProcessGroup.cpp src/platform/posix/QuitOnSignal.cpp
                                 ${H}/platform/posix/ProcessGroupExtras.hpp
                                 $<IF:$<BOOL:${APPLE}>,src/platform/macos/ProcessGroupExtras.cpp,src/platform/linux/ProcessGroupExtras.cpp>)
endif()
target_include_directories(fdl-gui PRIVATE include)
target_link_libraries(fdl-gui PRIVATE fdl_core Qt6::Widgets Qt6::Network)
install(TARGETS fdl-gui RUNTIME DESTINATION bin BUNDLE DESTINATION .)

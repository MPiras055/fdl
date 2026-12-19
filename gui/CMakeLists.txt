# fdl-gui: the Qt application. Headers in include/fdl/gui/<module>/, sources in
# src/<module>/. Headers are listed too, so AUTOMOC finds the Q_OBJECT classes.
set(CMAKE_AUTOMOC ON)
set(H include/fdl/gui)
add_executable(fdl-gui WIN32 MACOSX_BUNDLE
  src/app/main.cpp
  src/app/MainWindow.cpp             ${H}/app/MainWindow.hpp
  src/app/Client.cpp                 ${H}/app/Client.hpp
  src/app/DownloadModel.cpp          ${H}/app/DownloadModel.hpp
  src/app/ClipboardWatcher.cpp       ${H}/app/ClipboardWatcher.hpp
                                     ${H}/app/Format.hpp
  src/dialogs/AddDownloadDialog.cpp  ${H}/dialogs/AddDownloadDialog.hpp
  src/dialogs/CleanupDialog.cpp      ${H}/dialogs/CleanupDialog.hpp
  src/dialogs/PlaylistDialog.cpp     ${H}/dialogs/PlaylistDialog.hpp
  src/ui/DialogKit.cpp               ${H}/ui/DialogKit.hpp
  src/dialogs/MediaDownloadDialog.cpp  ${H}/dialogs/MediaDownloadDialog.hpp
  src/dialogs/ProgressDialog.cpp     ${H}/dialogs/ProgressDialog.hpp
  src/dialogs/SettingsDialog.cpp     ${H}/dialogs/SettingsDialog.hpp
  src/ui/Theme.cpp                   ${H}/ui/Theme.hpp
  src/ui/FolderPicker.cpp            ${H}/ui/FolderPicker.hpp
  src/ui/ConnectionList.cpp          ${H}/ui/ConnectionList.hpp
  src/ui/SpeedCard.cpp               ${H}/ui/SpeedCard.hpp
  src/ui/Icons.cpp                   ${H}/ui/Icons.hpp
  src/ui/FileBadge.cpp               ${H}/ui/FileBadge.hpp
  src/ui/ElidedLabel.cpp             ${H}/ui/ElidedLabel.hpp
  src/ui/DetailPane.cpp              ${H}/ui/DetailPane.hpp
)
target_include_directories(fdl-gui PRIVATE include)
target_compile_definitions(fdl-gui PRIVATE FDL_EXE_SUFFIX="${CMAKE_EXECUTABLE_SUFFIX}")
target_link_libraries(fdl-gui PRIVATE fdl_service Qt6::Widgets Qt6::Network)
install(TARGETS fdl-gui RUNTIME DESTINATION bin BUNDLE DESTINATION .)

# A WIN32 (no console) program that starts in main() rather than WinMain().
if(MSVC)
  target_link_options(fdl-gui PRIVATE /ENTRY:mainCRTStartup)
endif()

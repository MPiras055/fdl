# fdl-host: the native-messaging bridge between the browser and fdl-gui.
add_executable(fdl-host src/fdl-host.cpp
  $<IF:$<BOOL:${WIN32}>,src/platform/win32/Stdio.cpp,src/platform/posix/Stdio.cpp>)
# Ipc.hpp (the socket name) is shared with the daemon and the window.
target_include_directories(fdl-host PRIVATE include ${PROJECT_SOURCE_DIR}/service/include)
target_compile_definitions(fdl-host PRIVATE FDL_EXE_SUFFIX="${CMAKE_EXECUTABLE_SUFFIX}")
target_link_libraries(fdl-host PRIVATE Qt6::Network)
install(TARGETS fdl-host RUNTIME DESTINATION bin)

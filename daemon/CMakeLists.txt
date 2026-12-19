# fdl-daemon: the download engine without windows. Started by the browser host or the window
# when needed; it keeps downloads going while no window is open.
add_executable(fdl-daemon src/fdl-daemon.cpp)
target_link_libraries(fdl-daemon PRIVATE fdl_service)
install(TARGETS fdl-daemon RUNTIME DESTINATION bin)

# Windows: no console window behind the daemon (it is started by the browser host and the window).
if(WIN32 AND MSVC)
  target_link_options(fdl-daemon PRIVATE /SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup)
elseif(WIN32)
  target_link_options(fdl-daemon PRIVATE -mwindows)
endif()

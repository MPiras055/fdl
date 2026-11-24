# fdl-daemon: the download engine without windows. Started by the browser host or the window
# when needed; it keeps downloads going while no window is open.
add_executable(fdl-daemon src/fdl-daemon.cpp)
target_link_libraries(fdl-daemon PRIVATE fdl_service)
install(TARGETS fdl-daemon RUNTIME DESTINATION bin)

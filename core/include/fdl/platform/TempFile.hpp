#pragma once
// A temporary file only the current user can read (for browser cookies handed to yt-dlp).
// Implemented in platform/posix/TempFile.cpp (mkstemps: mode 0600) and platform/win32/.
#include <filesystem>
#include <string_view>

namespace fdl::platform {

// Writes `contents` to a new file "<prefix>XXXXXX<suffix>" in the temp folder; empty path
// on failure. The caller deletes it.
std::filesystem::path writePrivateTempFile(std::string_view prefix, std::string_view suffix, std::string_view contents);

}  // namespace fdl::platform

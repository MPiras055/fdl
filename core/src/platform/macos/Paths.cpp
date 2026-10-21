#include "fdl/model/Settings.hpp"
#include "fdl/platform/Paths.hpp"

namespace fdl {

std::filesystem::path defaultDownloadDir() { return platform::homeDir("HOME") / "Downloads"; }

std::filesystem::path configDir() { return platform::homeDir("HOME") / "Library" / "Application Support" / "fdl"; }

}  // namespace fdl

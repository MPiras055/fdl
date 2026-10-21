#include "fdl/model/Settings.hpp"
#include "fdl/platform/Paths.hpp"

namespace fdl {

using platform::envPath;

std::filesystem::path defaultDownloadDir() {
    if (auto x = envPath("XDG_DOWNLOAD_DIR"); !x.empty()) return x;
    return platform::homeDir("HOME") / "Downloads";
}

std::filesystem::path configDir() {
    auto base = envPath("XDG_CONFIG_HOME");
    return (base.empty() ? platform::homeDir("HOME") / ".config" : base) / "fdl";
}

}  // namespace fdl

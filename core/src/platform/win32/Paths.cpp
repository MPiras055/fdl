#include "fdl/model/Settings.hpp"
#include "fdl/platform/Paths.hpp"

namespace fdl {

std::filesystem::path defaultDownloadDir() { return platform::homeDir("USERPROFILE") / "Downloads"; }

std::filesystem::path configDir() {
    auto base = platform::envPath("APPDATA");
    return (base.empty() ? platform::homeDir("USERPROFILE") : base) / "fdl";
}

}  // namespace fdl

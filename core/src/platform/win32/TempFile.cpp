#include "fdl/platform/TempFile.hpp"

#include <fstream>
#include <random>
#include <string>

namespace fdl::platform {

// The per-user temp folder (%TEMP%) is private to the user by default ACLs.
std::filesystem::path writePrivateTempFile(std::string_view prefix, std::string_view suffix, std::string_view contents) {
    std::error_code ec;
    auto dir = std::filesystem::temp_directory_path(ec);
    if (ec) return {};
    std::random_device rd;
    for (int attempt = 0; attempt < 16; ++attempt) {
        auto p = dir / (std::string(prefix) + std::to_string(rd()) + std::string(suffix));
        if (std::filesystem::exists(p, ec)) continue;
        std::ofstream f(p, std::ios::binary);
        if (!f.write(contents.data(), static_cast<std::streamsize>(contents.size()))) return {};
        return p;
    }
    return {};
}

}  // namespace fdl::platform

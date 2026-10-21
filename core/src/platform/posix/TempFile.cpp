#include "fdl/platform/TempFile.hpp"

#include <cstdlib>
#include <string>
#include <unistd.h>

namespace fdl::platform {

std::filesystem::path writePrivateTempFile(std::string_view prefix, std::string_view suffix, std::string_view contents) {
    std::error_code ec;
    auto dir = std::filesystem::temp_directory_path(ec);
    if (ec) return {};
    std::string name = (dir / prefix).string() + "XXXXXX" + std::string(suffix);
    int fd = ::mkstemps(name.data(), static_cast<int>(suffix.size()));  // created 0600
    if (fd < 0) return {};
    const char* p = contents.data();
    std::size_t left = contents.size();
    while (left > 0) {
        ssize_t n = ::write(fd, p, left);
        if (n <= 0) {
            ::close(fd);
            ::unlink(name.c_str());
            return {};
        }
        p += n;
        left -= static_cast<std::size_t>(n);
    }
    ::close(fd);
    return name;
}

}  // namespace fdl::platform

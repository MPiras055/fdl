#include "fdl/platform/File.hpp"

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace fdl {

namespace {
int fd(std::intptr_t h) { return static_cast<int>(h); }
}  // namespace

bool File::open(const std::filesystem::path& p, std::string* err) {
    close();
    h_ = ::open(p.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
    if (h_ < 0 && err) *err = "cannot open " + p.string() + ": " + std::strerror(errno);
    return h_ >= 0;
}

bool File::isOpen() const { return h_ >= 0; }

bool File::writeAt(std::int64_t offset, const void* data, std::size_t len) {
    const auto* p = static_cast<const char*>(data);
    while (len > 0) {
        ssize_t n = ::pwrite(fd(h_), p, len, static_cast<off_t>(offset));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        p += n;
        offset += n;
        len -= static_cast<std::size_t>(n);
    }
    return true;
}

bool File::resize(std::int64_t size) { return ::ftruncate(fd(h_), static_cast<off_t>(size)) == 0; }

std::int64_t File::size() const {
    struct stat st{};
    return ::fstat(fd(h_), &st) == 0 ? static_cast<std::int64_t>(st.st_size) : -1;
}

void File::close() {
    if (h_ >= 0) ::close(fd(h_));
    h_ = -1;
}

}  // namespace fdl

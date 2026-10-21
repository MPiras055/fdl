#include "fdl/platform/File.hpp"

#include <cerrno>
#include <cstring>
#include <fcntl.h>

namespace fdl {

bool File::preallocate(std::int64_t size, std::string* err) {
    // fallocate(2), not posix_fallocate(3): glibc emulates the latter by writing zeros on
    // filesystems without support, which would take minutes for a big file on NFS/FAT.
    if (::fallocate(static_cast<int>(h_), 0, 0, static_cast<off_t>(size)) == 0) return true;
    if (errno == EOPNOTSUPP || errno == ENOSYS) return resize(size);
    if (err) *err = errno == ENOSPC ? std::string("not enough disk space") : std::strerror(errno);
    return false;
}

}  // namespace fdl

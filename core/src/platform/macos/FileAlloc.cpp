#include "fdl/platform/File.hpp"

#include <cerrno>
#include <cstring>
#include <fcntl.h>

namespace fdl {

bool File::preallocate(std::int64_t size, std::string* err) {
    fstore_t st{};
    st.fst_flags = F_ALLOCATECONTIG;
    st.fst_posmode = F_PEOFPOSMODE;
    st.fst_length = size;
    int fd = static_cast<int>(h_);
    if (::fcntl(fd, F_PREALLOCATE, &st) == -1) {  // contiguous not possible: any blocks will do
        st.fst_flags = F_ALLOCATEALL;
        if (::fcntl(fd, F_PREALLOCATE, &st) == -1) {
            if (errno == ENOSPC) {
                if (err) *err = "not enough disk space";
                return false;
            }
        }
    }
    return resize(size);
}

}  // namespace fdl

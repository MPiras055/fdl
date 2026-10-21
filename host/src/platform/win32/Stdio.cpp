#include "fdl/host/platform/Stdio.hpp"

#include <cstdio>
#include <fcntl.h>
#include <io.h>

namespace fdl::platform {

void setBinaryStdio() {
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
}

}  // namespace fdl::platform

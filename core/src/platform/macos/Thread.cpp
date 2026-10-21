#include "fdl/platform/Thread.hpp"

#include <pthread.h>

namespace fdl::platform {

void setThreadName(const char* name) { pthread_setname_np(name); }  // macOS: the calling thread only

}  // namespace fdl::platform

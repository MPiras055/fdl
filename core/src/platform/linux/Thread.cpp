#include "fdl/platform/Thread.hpp"

#include <pthread.h>

namespace fdl::platform {

void setThreadName(const char* name) { pthread_setname_np(pthread_self(), name); }

}  // namespace fdl::platform

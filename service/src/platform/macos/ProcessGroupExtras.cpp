#include "fdl/service/platform/ProcessGroup.hpp"
#include "fdl/service/platform/posix/ProcessGroupExtras.hpp"

namespace fdl::platform {

void childSetupExtras() {}  // no parent-death signal on macOS

// No /proc to check a recorded group against, so never kill on a guess.
bool groupRunsMediaTools(qint64) { return false; }

}  // namespace fdl::platform

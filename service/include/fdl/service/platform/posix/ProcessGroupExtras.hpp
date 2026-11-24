#pragma once
// The parts of POSIX process-group handling that differ between Linux and macOS.

namespace fdl::platform {

// Runs in the child between fork and exec: only async-signal-safe calls allowed.
void childSetupExtras();

}  // namespace fdl::platform

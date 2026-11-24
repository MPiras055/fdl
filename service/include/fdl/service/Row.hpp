#pragma once
#include "fdl/model/Download.hpp"
#include "fdl/storage/Store.hpp"

namespace fdl {

// One entry of the download list: what is stored (and survives restarts) plus the live
// state the engine last reported.
struct Row {
    DownloadRecord rec;
    DownloadInfo info;
};

}  // namespace fdl

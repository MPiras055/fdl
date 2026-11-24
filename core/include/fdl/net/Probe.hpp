#pragma once
// What a server says about a URL before downloading it: size, whether byte ranges work,
// the file name, and the version (ETag / Last-Modified) used to validate resume data.
#include <cstdint>
#include <stop_token>
#include <string>

#include "fdl/model/Download.hpp"

namespace fdl {

struct ProbeResult {
    bool ok = false;
    std::string error;
    bool transient = false;       // failed in a way that may pass on a retry (429/502/503/504, timeouts)
    std::string effectiveUrl;
    std::int64_t size = -1;       // -1 = unknown
    bool resumable = false;       // server honours byte ranges
    std::string fileName;
    std::string contentType;
    std::string etag;
    std::string lastModified;
};

// Blocking HEAD (+ "Range: bytes=0-0" GET fallback) request; gives up soon after `stop`
// is requested.
ProbeResult probe(const DownloadRequest& req, const std::string& userAgent,
                  const std::string& proxy, const std::stop_token& stop = {});

}  // namespace fdl

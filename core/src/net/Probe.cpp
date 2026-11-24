#include <cctype>

#include "fdl/net/Http.hpp"
#include "fdl/net/Probe.hpp"
#include "fdl/net/Url.hpp"

namespace fdl {

namespace {

struct ProbeCtx {
    std::string disposition, contentType, etag, lastModified, acceptRanges, contentRange;
    long bodyBytes = 0;
};

std::string headerValue(const char* data, std::size_t len, const char* name) {
    std::string_view line(data, len);
    std::size_t n = std::char_traits<char>::length(name);
    if (line.size() <= n || line[n] != ':') return {};
    for (std::size_t i = 0; i < n; ++i)
        if (std::tolower(static_cast<unsigned char>(line[i])) != name[i]) return {};
    auto v = line.substr(n + 1);
    while (!v.empty() && (v.front() == ' ' || v.front() == '\t')) v.remove_prefix(1);
    while (!v.empty() && (v.back() == '\r' || v.back() == '\n' || v.back() == ' ')) v.remove_suffix(1);
    return std::string(v);
}

std::size_t onHeader(char* data, std::size_t size, std::size_t n, void* user) {
    auto* c = static_cast<ProbeCtx*>(user);
    std::size_t len = size * n;
    if (len >= 5 && std::string_view(data, 5) == "HTTP/") {  // new response (redirect): reset
        *c = ProbeCtx{};
        return len;
    }
    auto set = [&](std::string& dst, const char* name) {
        auto v = headerValue(data, len, name);
        if (!v.empty()) dst = v;
    };
    set(c->disposition, "content-disposition");
    set(c->contentType, "content-type");
    set(c->etag, "etag");
    set(c->lastModified, "last-modified");
    set(c->acceptRanges, "accept-ranges");
    set(c->contentRange, "content-range");
    return len;
}

std::size_t onBody(char*, std::size_t size, std::size_t n, void* user) {
    auto* c = static_cast<ProbeCtx*>(user);
    c->bodyBytes += static_cast<long>(size * n);
    // We only asked for one byte; abort if the server sends the whole file instead.
    return c->bodyBytes > 1 ? 0 : size * n;
}

bool isHttp(const std::string& url) {
    auto u = Url::parse(url);
    return u && (u->scheme == "http" || u->scheme == "https");
}

}  // namespace

ProbeResult probe(const DownloadRequest& req, const std::string& userAgent, const std::string& proxy,
                  const std::stop_token& stop) {
    ensureCurlInit();
    ProbeResult r;
    if (!Url::parse(req.url)) {
        r.error = "invalid URL";
        return r;
    }
    const bool http = isHttp(req.url);
    char errbuf[CURL_ERROR_SIZE] = {};

    auto runOnce = [&](bool head, ProbeCtx& ctx, long& code) -> CURLcode {
        CURL* h = curl_easy_init();
        curl_slist* hdrs = applyCommonOptions(h, req, userAgent, proxy);
        curl_easy_setopt(h, CURLOPT_URL, req.url.c_str());
        curl_easy_setopt(h, CURLOPT_ERRORBUFFER, errbuf);
        abortOnStop(h, &stop);
        curl_easy_setopt(h, CURLOPT_HEADERFUNCTION, onHeader);
        curl_easy_setopt(h, CURLOPT_HEADERDATA, &ctx);
        curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, onBody);
        curl_easy_setopt(h, CURLOPT_WRITEDATA, &ctx);
        if (head) {
            curl_easy_setopt(h, CURLOPT_NOBODY, 1L);
            if (!http) curl_easy_setopt(h, CURLOPT_FILETIME, 1L);
        } else {
            curl_easy_setopt(h, CURLOPT_RANGE, "0-0");
        }
        errbuf[0] = 0;
        CURLcode rc = curl_easy_perform(h);
        code = 0;
        curl_easy_getinfo(h, CURLINFO_RESPONSE_CODE, &code);
        if (rc == CURLE_OK || rc == CURLE_WRITE_ERROR) {
            char* eff = nullptr;
            curl_easy_getinfo(h, CURLINFO_EFFECTIVE_URL, &eff);
            if (eff) r.effectiveUrl = eff;
            curl_off_t len = -1;
            curl_easy_getinfo(h, CURLINFO_CONTENT_LENGTH_DOWNLOAD_T, &len);
            if (head && len >= 0) r.size = len;
        }
        curl_easy_cleanup(h);
        curl_slist_free_all(hdrs);
        return rc;
    };

    ProbeCtx ctx;
    long code = 0, gcode = 0;
    CURLcode rc = runOnce(true, ctx, code);
    bool headOk = rc == CURLE_OK;
    if (headOk) {
        r.etag = ctx.etag;
        r.lastModified = ctx.lastModified;
        r.contentType = ctx.contentType;
        if (!ctx.disposition.empty()) r.fileName = fileNameFromContentDisposition(ctx.disposition);
        if (!http) r.resumable = r.size > 0;  // FTP/SFTP/file: REST/offsets always work
        else r.resumable = r.size > 0 && ctx.acceptRanges.find("bytes") != std::string::npos;
    }

    // Many servers reject HEAD or don't advertise Accept-Ranges but honour Range anyway.
    if (http && headOk && r.size == 0) r.size = -1;  // dynamic pages often answer HEAD with length 0
    if (http && (!headOk || !r.resumable)) {
        ProbeCtx g;
        CURLcode grc = runOnce(false, g, gcode);
        if (grc == CURLE_OK || grc == CURLE_WRITE_ERROR) {
            headOk = true;
            if (r.fileName.empty() && !g.disposition.empty())
                r.fileName = fileNameFromContentDisposition(g.disposition);
            if (r.etag.empty()) r.etag = g.etag;
            if (r.lastModified.empty()) r.lastModified = g.lastModified;
            if (r.contentType.empty()) r.contentType = g.contentType;
            // "bytes 0-0/12345"
            if (gcode == 206) {
                auto slash = g.contentRange.rfind('/');
                if (slash != std::string::npos && g.contentRange.compare(slash + 1, 1, "*") != 0) {
                    try {
                        r.size = std::stoll(g.contentRange.substr(slash + 1));
                        r.resumable = r.size > 0;
                    } catch (const std::exception&) {
                        r.size = -1;  // garbled Content-Range: size stays unknown
                    }
                }
            }
        } else if (!headOk) {
            rc = grc;
        }
    }

    if (!headOk) {
        r.error = errbuf[0] ? errbuf : curl_easy_strerror(rc);
        // A busy server or a slow answer may be fine a moment later; a 404 will not.
        auto busy = [](long c) { return c == 429 || c == 502 || c == 503 || c == 504; };
        r.transient = busy(gcode) || (busy(code) && gcode == 0) || rc == CURLE_OPERATION_TIMEDOUT || rc == CURLE_GOT_NOTHING ||
                      rc == CURLE_RECV_ERROR;
        return r;
    }
    if (r.effectiveUrl.empty()) r.effectiveUrl = req.url;
    if (r.fileName.empty()) r.fileName = fileNameFromUrl(r.effectiveUrl);
    if (r.fileName.empty()) r.fileName = fileNameFromUrl(req.url);
    if (r.fileName.empty()) r.fileName = "download";
    r.ok = true;
    return r;
}

}  // namespace fdl

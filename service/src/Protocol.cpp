#include "fdl/service/Protocol.hpp"

#include "fdl/model/ErrorText.hpp"

#include <nlohmann/json.hpp>

namespace fdl {

using nlohmann::json;

namespace {

json extractToJson(const ExtractInfo& e) {
    return {{"active", e.active}, {"phase", e.phase}, {"done", e.done}, {"total", e.total},
            {"filesDone", e.filesDone}, {"filesTotal", e.filesTotal}, {"threads", e.threads},
            {"speed", e.speed}, {"current", e.current}, {"destDir", e.destDir}, {"error", e.error}};
}

ExtractInfo extractFromJson(const json& j) {
    ExtractInfo e;
    if (!j.is_object()) return e;
    e.active = j.value("active", false);
    e.phase = j.value("phase", std::string{});
    e.done = j.value("done", std::int64_t{0});
    e.total = j.value("total", std::int64_t{-1});
    e.filesDone = j.value("filesDone", 0);
    e.filesTotal = j.value("filesTotal", -1);
    e.threads = j.value("threads", 1);
    e.speed = j.value("speed", 0.0);
    e.current = j.value("current", std::string{});
    e.destDir = j.value("destDir", std::string{});
    e.error = j.value("error", std::string{});
    return e;
}

}  // namespace

json infoToJson(const DownloadInfo& i, bool detail) {
    json j = {{"id", i.id}, {"url", i.url}, {"path", i.path}, {"fileName", i.fileName},
              {"state", toString(i.state)}, {"error", i.state == State::Failed ? explainError(i.error).text : i.error},
              {"restart", i.state == State::Failed && explainError(i.error).restart},
              {"dead", i.state == State::Failed && explainError(i.error).dead}, {"note", i.note}, {"size", i.size},
              {"downloaded", i.downloaded}, {"speed", i.speed}, {"eta", i.eta}, {"resumable", i.resumable},
              {"active", i.activeConnections}, {"target", i.targetConnections}, {"max", i.maxConnections},
              {"wire", i.wireBytes}, {"requests", i.requests}, {"failedRequests", i.failedRequests},
              {"newConnections", i.newConnections}, {"avgWaitMs", i.avgWaitMs}};
    if (i.extract.active || !i.extract.error.empty()) j["extract"] = extractToJson(i.extract);
    if (detail) {
        auto segs = json::array(), conns = json::array();
        for (const auto& s : i.segments) segs.push_back({s.start, s.end, s.downloaded});
        for (const auto& c : i.conns) conns.push_back({c.active, c.speed, c.retries});
        j["segments"] = std::move(segs);
        j["conns"] = std::move(conns);
    }
    return j;
}

DownloadInfo infoFromJson(const json& j) {
    DownloadInfo i;
    i.id = j.value("id", DownloadId{0});
    i.url = j.value("url", std::string{});
    i.path = j.value("path", std::string{});
    i.fileName = j.value("fileName", std::string{});
    i.state = stateFromString(j.value("state", std::string{"Queued"}));
    i.error = j.value("error", std::string{});
    i.note = j.value("note", std::string{});
    i.size = j.value("size", std::int64_t{-1});
    i.downloaded = j.value("downloaded", std::int64_t{0});
    i.speed = j.value("speed", 0.0);
    i.eta = j.value("eta", -1.0);
    i.resumable = j.value("resumable", false);
    i.activeConnections = j.value("active", 0);
    i.targetConnections = j.value("target", 0);
    i.maxConnections = j.value("max", 0);
    i.restartable = j.value("restart", false);
    i.dead = j.value("dead", false);
    i.wireBytes = j.value("wire", std::int64_t{0});
    i.requests = j.value("requests", 0);
    i.failedRequests = j.value("failedRequests", 0);
    i.newConnections = j.value("newConnections", 0);
    i.avgWaitMs = j.value("avgWaitMs", 0.0);
    if (j.contains("extract")) i.extract = extractFromJson(j["extract"]);
    if (j.contains("segments"))
        for (const auto& s : j["segments"]) i.segments.push_back({s.at(0), s.at(1), s.at(2)});
    if (j.contains("conns"))
        for (const auto& c : j["conns"]) i.conns.push_back({c.at(0), c.at(1), c.at(2)});
    return i;
}

json recordToJson(const DownloadRecord& r) {
    return {{"id", r.id}, {"request", r.request}, {"path", r.path}, {"size", r.size},
            {"downloaded", r.downloaded}, {"state", toString(r.state)}, {"category", r.category},
            {"addedAt", r.addedAt}, {"finishedAt", r.finishedAt}, {"error", r.error}};
}

DownloadRecord recordFromJson(const json& j) {
    DownloadRecord r;
    r.id = j.value("id", DownloadId{0});
    if (j.contains("request")) r.request = j["request"].get<DownloadRequest>();
    r.path = j.value("path", std::string{});
    r.size = j.value("size", std::int64_t{-1});
    r.downloaded = j.value("downloaded", std::int64_t{0});
    r.state = stateFromString(j.value("state", std::string{"Queued"}));
    r.category = j.value("category", std::string{});
    r.addedAt = j.value("addedAt", std::int64_t{0});
    r.finishedAt = j.value("finishedAt", std::int64_t{0});
    r.error = j.value("error", std::string{});
    return r;
}

json rowToJson(const Row& r, bool detail) { return {{"rec", recordToJson(r.rec)}, {"info", infoToJson(r.info, detail)}}; }

Row rowFromJson(const json& j) { return {recordFromJson(j.at("rec")), infoFromJson(j.at("info"))}; }

json mediaInfoToJson(const MediaInfo& m) {
    json j = {{"id", m.id}, {"title", m.title}, {"extractor", m.extractor}, {"webpageUrl", m.webpageUrl},
              {"thumbnail", m.thumbnail}, {"duration", m.duration}};
    auto formats = json::array();
    for (const auto& f : m.formats)
        formats.push_back({{"id", f.id}, {"ext", f.ext}, {"url", f.url}, {"vcodec", f.vcodec}, {"acodec", f.acodec},
                           {"protocol", f.protocol}, {"note", f.note}, {"language", f.language}, {"height", f.height},
                           {"fps", f.fps}, {"tbr", f.tbr}, {"abr", f.abr}, {"filesize", f.filesize},
                           {"languagePreference", f.languagePreference}, {"chunkSize", f.chunkSize},
                           {"headers", f.headers}, {"cookies", f.cookies}});
    j["formats"] = std::move(formats);
    auto subs = json::array();
    for (const auto& s : m.subtitles)
        subs.push_back({{"language", s.language}, {"name", s.name}, {"ext", s.ext}, {"url", s.url}, {"hls", s.hls}});
    j["subtitles"] = std::move(subs);
    return j;
}

MediaInfo mediaInfoFromJson(const json& j) {
    MediaInfo m;
    m.id = j.value("id", std::string{});
    m.title = j.value("title", std::string{});
    m.extractor = j.value("extractor", std::string{});
    m.webpageUrl = j.value("webpageUrl", std::string{});
    m.thumbnail = j.value("thumbnail", std::string{});
    m.duration = j.value("duration", 0.0);
    for (const auto& e : j.value("formats", json::array())) {
        MediaFormat f;
        f.id = e.value("id", std::string{});
        f.ext = e.value("ext", std::string{});
        f.url = e.value("url", std::string{});
        f.vcodec = e.value("vcodec", std::string{});
        f.acodec = e.value("acodec", std::string{});
        f.protocol = e.value("protocol", std::string{});
        f.note = e.value("note", std::string{});
        f.language = e.value("language", std::string{});
        f.height = e.value("height", 0);
        f.fps = e.value("fps", 0);
        f.tbr = e.value("tbr", 0.0);
        f.abr = e.value("abr", 0.0);
        f.filesize = e.value("filesize", std::int64_t{-1});
        f.languagePreference = e.value("languagePreference", 0);
        f.chunkSize = e.value("chunkSize", std::int64_t{0});
        f.headers = e.value("headers", std::vector<std::string>{});
        f.cookies = e.value("cookies", std::string{});
        m.formats.push_back(std::move(f));
    }
    for (const auto& e : j.value("subtitles", json::array()))
        m.subtitles.push_back({e.value("language", std::string{}), e.value("name", std::string{}),
                               e.value("ext", std::string{}), e.value("url", std::string{}), e.value("hls", false)});
    return m;
}

}  // namespace fdl

#include "fdl/model/Download.hpp"

#include <nlohmann/json.hpp>  // IWYU pragma: keep (to_json/from_json bodies)

namespace fdl {

namespace {
constexpr const char* kStateNames[] = {"queued", "probing", "downloading", "paused", "completed", "failed", "extracting"};
}

const char* toString(State s) { return kStateNames[static_cast<int>(s)]; }

State stateFromString(const std::string& s) {
    for (int i = 0; i < 7; ++i)
        if (s == kStateNames[i]) return static_cast<State>(i);
    return State::Paused;
}

void to_json(nlohmann::json& j, const DownloadRequest& r) {
    j = nlohmann::json{{"id", r.id},           {"url", r.url},
                       {"dir", r.dir},         {"fileName", r.fileName},
                       {"referrer", r.referrer}, {"cookies", r.cookies},
                       {"userAgent", r.userAgent}, {"headers", r.headers},
                       {"username", r.username}, {"password", r.password},
                       {"proxy", r.proxy},     {"connections", r.connections},
                       {"handler", r.handler}, {"handlerData", r.handlerData},
                       {"resumeKey", r.resumeKey}, {"maxRequestSize", r.maxRequestSize},
                       {"protocol", r.protocol}, {"expectedSize", r.expectedSize},
                       {"checksum", r.checksum}};
}

void from_json(const nlohmann::json& j, DownloadRequest& r) {
    DownloadRequest d;
    r.id = j.value("id", d.id);
    r.url = j.value("url", d.url);
    r.dir = j.value("dir", d.dir);
    r.fileName = j.value("fileName", d.fileName);
    r.referrer = j.value("referrer", d.referrer);
    r.cookies = j.value("cookies", d.cookies);
    r.userAgent = j.value("userAgent", d.userAgent);
    r.headers = j.value("headers", d.headers);
    r.username = j.value("username", d.username);
    r.password = j.value("password", d.password);
    r.proxy = j.value("proxy", d.proxy);
    r.connections = j.value("connections", d.connections);
    r.handler = j.value("handler", d.handler);
    r.handlerData = j.value("handlerData", d.handlerData);
    r.resumeKey = j.value("resumeKey", d.resumeKey);
    r.maxRequestSize = j.value("maxRequestSize", d.maxRequestSize);
    r.protocol = j.value("protocol", d.protocol);
    r.expectedSize = j.value("expectedSize", d.expectedSize);
    r.checksum = j.value("checksum", d.checksum);
}

}  // namespace fdl

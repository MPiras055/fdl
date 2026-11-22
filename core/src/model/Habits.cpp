#include "fdl/model/Habits.hpp"

#include <algorithm>
#include <filesystem>

#include <nlohmann/json.hpp>

#include "fdl/net/Url.hpp"

namespace fdl {

namespace {

std::string hostOf(std::string_view url) {
    auto u = Url::parse(url);
    if (!u) return {};
    std::string h = u->host;
    std::transform(h.begin(), h.end(), h.begin(), [](unsigned char c) { return std::tolower(c); });
    for (std::string_view prefix : {"www.", "m.", "player."})
        if (h.rfind(prefix, 0) == 0 && h.size() > prefix.size() + 3) h.erase(0, prefix.size());
    return h;
}

bool same(const Choice& a, const Choice& b) {
    return a.dir == b.dir && a.format == b.format && a.audio == b.audio && a.subs == b.subs && a.subFormat == b.subFormat;
}

}  // namespace

std::string Habits::siteKey(std::string_view url) {
    auto h = hostOf(url);
    return h.empty() ? std::string{} : "site:" + h;
}

std::string Habits::fileKey(std::string_view url) {
    auto h = hostOf(url);
    if (h.empty()) return {};
    auto ext = std::filesystem::path(fileNameFromUrl(url)).extension().string();
    if (!ext.empty()) ext.erase(0, 1);
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return std::tolower(c); });
    return "file:" + h + "|" + ext;
}

void Habits::record(const std::string& key, Choice c) {
    if (key.empty()) return;
    auto& list = history_[key];
    list.push_back(std::move(c));
    if (list.size() > kPerKey) list.erase(list.begin(), list.end() - kPerKey);
    if (history_.size() > kMaxKeys) {  // forget the key that was used longest ago
        auto oldest = std::min_element(history_.begin(), history_.end(), [](const auto& a, const auto& b) {
            return a.second.back().at < b.second.back().at;
        });
        if (oldest->first != key) history_.erase(oldest);
    }
}

Verdict Habits::judge(const std::vector<std::string>& keys) const {
    for (const auto& key : keys) {
        auto it = history_.find(key);
        if (key.empty() || it == history_.end() || it->second.empty()) continue;
        const auto& list = it->second;
        Verdict v;
        v.known = true;
        v.choice = list.back();
        std::size_t n = std::min(kRecent, list.size());
        bool agree = true;
        for (std::size_t k = list.size() - n; k < list.size(); ++k)
            if (list[k].renamed || !same(list[k], list.back())) agree = false;
        v.confident = agree;
        return v;
    }
    return {};
}

nlohmann::json Habits::toJson() const {
    nlohmann::json j = nlohmann::json::object();
    for (const auto& [key, list] : history_) {
        auto arr = nlohmann::json::array();
        for (const auto& c : list)
            arr.push_back({{"dir", c.dir}, {"renamed", c.renamed}, {"format", c.format}, {"audio", c.audio},
                           {"subs", c.subs}, {"subFormat", c.subFormat}, {"at", c.at}});
        j[key] = std::move(arr);
    }
    return j;
}

Habits Habits::fromJson(const nlohmann::json& j) {
    Habits h;
    if (!j.is_object()) return h;
    for (const auto& [key, arr] : j.items()) {
        if (!arr.is_array()) continue;
        for (const auto& e : arr) {
            if (!e.is_object()) continue;
            Choice c;
            c.dir = e.value("dir", std::string{});
            c.renamed = e.value("renamed", false);
            c.format = e.value("format", std::string{});
            c.audio = e.value("audio", std::string{});
            c.subs = e.value("subs", std::vector<std::string>{});
            c.subFormat = e.value("subFormat", std::string{});
            c.at = e.value("at", std::int64_t{0});
            h.history_[key].push_back(std::move(c));
        }
    }
    return h;
}

}  // namespace fdl

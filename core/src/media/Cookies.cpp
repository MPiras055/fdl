#include "fdl/media/Cookies.hpp"

#include <nlohmann/json.hpp>

namespace fdl {

std::string netscapeCookies(const std::string& cookiesJson) {
    if (cookiesJson.empty()) return {};
    auto list = nlohmann::json::parse(cookiesJson, nullptr, false);
    if (!list.is_array() || list.empty()) return {};
    std::string text = "# Netscape HTTP Cookie File\n";
    bool any = false;
    auto field = [](std::string s) {  // tabs/newlines would break the format
        for (auto& ch : s)
            if (ch == '\t' || ch == '\n' || ch == '\r') ch = ' ';
        return s;
    };
    for (const auto& c : list) {
        if (!c.is_object()) continue;
        std::string domain = c.value("domain", std::string{});
        std::string name = c.value("name", std::string{});
        if (domain.empty() || name.empty()) continue;
        bool hostOnly = c.value("hostOnly", false);
        if (hostOnly && domain.front() == '.') domain.erase(0, 1);
        if (!hostOnly && domain.front() != '.') domain.insert(0, ".");
        auto expires = static_cast<long long>(c.value("expirationDate", 0.0));  // 0 = session cookie
        text += field(domain) + '\t' + (hostOnly ? "FALSE" : "TRUE") + '\t' + field(c.value("path", std::string{"/"})) +
                '\t' + (c.value("secure", false) ? "TRUE" : "FALSE") + '\t' + std::to_string(expires) + '\t' + field(name) +
                '\t' + field(c.value("value", std::string{})) + '\n';
        any = true;
    }
    return any ? text : std::string{};
}

}  // namespace fdl

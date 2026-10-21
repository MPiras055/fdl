#include "fdl/net/Url.hpp"

#include <format>

#include <algorithm>
#include <cctype>

namespace fdl {

namespace {
std::string lower(std::string_view s) {
    std::string r(s);
    std::transform(r.begin(), r.end(), r.begin(), [](unsigned char c) { return std::tolower(c); });
    return r;
}

int hexValue(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

std::string_view trim(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    return s;
}
}  // namespace

std::optional<Url> Url::parse(std::string_view text) {
    text = trim(text);
    auto schemeEnd = text.find("://");
    if (schemeEnd == std::string_view::npos || schemeEnd == 0) return std::nullopt;
    Url u;
    u.scheme = lower(text.substr(0, schemeEnd));
    if (!std::all_of(u.scheme.begin(), u.scheme.end(),
                     [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '+' || c == '-' || c == '.'; }))
        return std::nullopt;
    auto rest = text.substr(schemeEnd + 3);
    auto authEnd = rest.find_first_of("/?#");
    auto authority = rest.substr(0, authEnd);
    rest = authEnd == std::string_view::npos ? std::string_view{} : rest.substr(authEnd);

    if (auto at = authority.rfind('@'); at != std::string_view::npos) authority.remove_prefix(at + 1);
    if (!authority.empty() && authority.front() == '[') {  // IPv6 literal
        auto close = authority.find(']');
        if (close == std::string_view::npos) return std::nullopt;
        u.host = std::string(authority.substr(0, close + 1));
        authority.remove_prefix(close + 1);
        if (!authority.empty() && authority.front() != ':') return std::nullopt;
    } else {
        auto colon = authority.rfind(':');
        u.host = lower(authority.substr(0, colon));
        authority = colon == std::string_view::npos ? std::string_view{} : authority.substr(colon);
    }
    if (!authority.empty()) {  // ":port"
        auto digits = authority.substr(1);
        if (digits.empty() || digits.size() > 5 ||
            !std::all_of(digits.begin(), digits.end(), [](char c) { return std::isdigit(static_cast<unsigned char>(c)); }))
            return std::nullopt;
        u.port = std::stoi(std::string(digits));
    }
    if (u.host.empty()) return std::nullopt;

    if (auto hash = rest.find('#'); hash != std::string_view::npos) rest = rest.substr(0, hash);
    auto q = rest.find('?');
    u.path = std::string(rest.substr(0, q));
    if (q != std::string_view::npos) u.query = std::string(rest.substr(q + 1));
    if (u.path.empty()) u.path = "/";
    return u;
}

std::string percentDecode(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size()) {
            int hi = hexValue(s[i + 1]), lo = hexValue(s[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>(hi * 16 + lo));
                i += 2;
                continue;
            }
        }
        out.push_back(s[i]);
    }
    return out;
}

std::string sanitizeFileName(std::string_view name) {
    std::string out;
    for (unsigned char c : name) {
        if (c < 0x20 || c == 0x7f) continue;
        if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' ||
            c == '>' || c == '|')
            out.push_back('_');
        else
            out.push_back(static_cast<char>(c));
    }
    auto t = trim(out);
    while (!t.empty() && t.back() == '.') t.remove_suffix(1);  // Windows strips trailing dots
    std::string r(t);
    if (r == "." || r == "..") r.clear();
    return r;
}

std::string fileNameFromUrl(std::string_view url) {
    auto u = Url::parse(url);
    if (!u) return {};
    auto slash = u->path.rfind('/');
    auto last = slash == std::string::npos ? u->path : u->path.substr(slash + 1);
    return sanitizeFileName(percentDecode(last));
}

std::string fileNameFromContentDisposition(std::string_view header) {
    std::string plain, extended;
    std::size_t pos = 0;
    while (pos < header.size()) {
        auto semi = header.find(';', pos);
        // A quoted value may contain ';' - extend to the closing quote.
        auto eq = header.find('=', pos);
        if (eq != std::string_view::npos && (semi == std::string_view::npos || eq < semi)) {
            auto v = trim(header.substr(eq + 1));
            if (!v.empty() && v.front() == '"') {
                auto close = header.find('"', header.find('"', eq) + 1);
                if (close != std::string_view::npos) semi = header.find(';', close);
            }
        }
        auto part = trim(header.substr(pos, semi == std::string_view::npos ? std::string_view::npos : semi - pos));
        pos = semi == std::string_view::npos ? header.size() : semi + 1;

        auto e = part.find('=');
        if (e == std::string_view::npos) continue;
        auto key = lower(trim(part.substr(0, e)));
        auto val = trim(part.substr(e + 1));
        if (key == "filename*") {
            // charset'lang'percent-encoded
            auto q1 = val.find('\'');
            auto q2 = q1 == std::string_view::npos ? q1 : val.find('\'', q1 + 1);
            if (q2 != std::string_view::npos) extended = percentDecode(val.substr(q2 + 1));
        } else if (key == "filename") {
            if (val.size() >= 2 && val.front() == '"' && val.back() == '"') {
                std::string unq;
                for (std::size_t i = 1; i + 1 < val.size(); ++i) {
                    if (val[i] == '\\' && i + 2 < val.size()) ++i;
                    unq.push_back(val[i]);
                }
                plain = unq;
            } else {
                plain = std::string(val);
            }
        }
    }
    auto chosen = !extended.empty() ? extended : plain;
    // Some servers send a full path; keep the last component.
    if (auto s = chosen.find_last_of("/\\"); s != std::string::npos) chosen = chosen.substr(s + 1);
    return sanitizeFileName(chosen);
}

std::filesystem::path uniquePath(const std::filesystem::path& p) {
    std::error_code ec;
    if (!std::filesystem::exists(p, ec)) return p;
    auto stem = p.stem().string(), ext = p.extension().string();
    for (int i = 1;; ++i) {
        auto cand = p.parent_path() / std::format("{} ({}){}", stem, i, ext);
        if (!std::filesystem::exists(cand, ec)) return cand;
    }
}

}  // namespace fdl

#include "fdl/update/Release.hpp"

#include <openssl/evp.h>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <fstream>
#include <nlohmann/json.hpp>

#include "fdl/util/Checksum.hpp"

namespace fdl::update {

namespace {

bool parseNumber(std::string_view s, int& out) {
    if (s.empty() || s.size() > 9) return false;
    auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), out);
    return ec == std::errc{} && p == s.data() + s.size();
}

bool allDigits(std::string_view s) {
    return !s.empty() && std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isdigit(c); });
}

std::vector<std::string_view> split(std::string_view s, char sep) {
    std::vector<std::string_view> out;
    while (true) {
        auto i = s.find(sep);
        out.push_back(s.substr(0, i));
        if (i == std::string_view::npos) return out;
        s.remove_prefix(i + 1);
    }
}

int hexValue(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

std::string lower(std::string_view s) {
    std::string r(s);
    for (auto& c : r) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return r;
}

bool endsWith(std::string_view s, std::string_view suffix) { return s.size() >= suffix.size() && s.substr(s.size() - suffix.size()) == suffix; }

}  // namespace

std::optional<Version> parseVersion(std::string_view text) {
    if (!text.empty() && (text.front() == 'v' || text.front() == 'V')) text.remove_prefix(1);
    if (auto plus = text.find('+'); plus != std::string_view::npos) text = text.substr(0, plus);
    Version v;
    if (auto dash = text.find('-'); dash != std::string_view::npos) {
        v.pre = std::string(text.substr(dash + 1));
        text = text.substr(0, dash);
        if (v.pre.empty()) return std::nullopt;
    }
    auto parts = split(text, '.');
    if (parts.size() != 3) return std::nullopt;
    if (!parseNumber(parts[0], v.major) || !parseNumber(parts[1], v.minor) || !parseNumber(parts[2], v.patch)) return std::nullopt;
    return v;
}

bool isNewer(const Version& a, const Version& b) {
    if (a.major != b.major) return a.major > b.major;
    if (a.minor != b.minor) return a.minor > b.minor;
    if (a.patch != b.patch) return a.patch > b.patch;
    if (a.pre == b.pre) return false;
    if (a.pre.empty()) return true;   // a release outranks its own pre-releases
    if (b.pre.empty()) return false;
    auto x = split(a.pre, '.'), y = split(b.pre, '.');
    for (std::size_t i = 0; i < std::min(x.size(), y.size()); ++i) {
        if (x[i] == y[i]) continue;
        bool nx = allDigits(x[i]), ny = allDigits(y[i]);
        if (nx && ny) {
            int p = 0, q = 0;
            if (parseNumber(x[i], p) && parseNumber(y[i], q)) return p > q;
        }
        if (nx != ny) return ny;  // numbers rank below words
        return x[i] > y[i];
    }
    return x.size() > y.size();
}

std::string toString(const Version& v) {
    return std::to_string(v.major) + "." + std::to_string(v.minor) + "." + std::to_string(v.patch) + (v.pre.empty() ? "" : "-" + v.pre);
}

const Asset* Release::find(std::string_view name) const {
    for (const auto& a : assets)
        if (a.name == name) return &a;
    return nullptr;
}

std::optional<Release> parseRelease(const nlohmann::json& j) {
    if (!j.is_object() || j.value("draft", false)) return std::nullopt;
    Release r;
    r.tag = j.value("tag_name", std::string{});
    auto v = parseVersion(r.tag);
    if (!v) return std::nullopt;
    r.version = *v;
    r.notes = j.value("body", std::string{});
    r.pageUrl = j.value("html_url", std::string{});
    r.prerelease = j.value("prerelease", false);
    if (j.contains("assets") && j["assets"].is_array())
        for (const auto& a : j["assets"]) {
            Asset x;
            x.name = a.value("name", std::string{});
            x.url = a.value("browser_download_url", std::string{});
            x.size = a.value("size", std::int64_t{0});
            // plain http is accepted only for this machine (the tests' stand-in for GitHub)
            if (!x.name.empty() && (x.url.starts_with("https://") || x.url.starts_with("http://127.0.0.1:") || x.url.starts_with("http://localhost:"))) r.assets.push_back(std::move(x));
        }
    return r;
}

std::string platformTag() {
#if defined(_WIN32)
    const char* os = "windows";
#elif defined(__APPLE__)
    const char* os = "macos";
#else
    const char* os = "linux";
#endif
#if defined(__x86_64__) || defined(_M_X64)
    const char* cpu = os[0] == 'w' ? "x64" : "x86_64";
#elif defined(__aarch64__) || defined(_M_ARM64)
    const char* cpu = "arm64";
#else
    const char* cpu = "unknown";
#endif
    return std::string(os) + "-" + cpu;
}

const Asset* installerFor(const Release& r, std::string_view platform) {
    const bool windows = platform.starts_with("windows"), linux = platform.starts_with("linux");
    if (!windows && !linux) return nullptr;
    const std::string mid = "-" + std::string(platform) + (windows ? "-setup.exe" : ".tar.gz");
    for (const auto& a : r.assets)
        if (a.name.starts_with("fdl-") && endsWith(a.name, mid)) return &a;
    return nullptr;
}

std::optional<std::string> checksumFor(std::string_view sums, std::string_view fileName) {
    while (!sums.empty()) {
        auto eol = sums.find('\n');
        std::string_view line = sums.substr(0, eol);
        sums = eol == std::string_view::npos ? std::string_view{} : sums.substr(eol + 1);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        auto sp = line.find_first_of(" \t");
        if (sp != 64) continue;
        std::string_view name = line.substr(sp);
        name.remove_prefix(name.find_first_not_of(" \t*") == std::string_view::npos ? name.size() : name.find_first_not_of(" \t*"));
        if (name != fileName) continue;
        std::string hex = lower(line.substr(0, 64));
        if (std::all_of(hex.begin(), hex.end(), [](char c) { return hexValue(c) >= 0; })) return hex;
    }
    return std::nullopt;
}

bool verifySignature(std::string_view message, std::string_view signature, std::string_view publicKeyHex) {
    if (publicKeyHex.size() != 64 || signature.size() != 64) return false;
    unsigned char key[32];
    for (int i = 0; i < 32; ++i) {
        int hi = hexValue(publicKeyHex[static_cast<std::size_t>(2 * i)]), lo = hexValue(publicKeyHex[static_cast<std::size_t>(2 * i + 1)]);
        if (hi < 0 || lo < 0) return false;
        key[i] = static_cast<unsigned char>(hi * 16 + lo);
    }
    EVP_PKEY* pkey = EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, nullptr, key, sizeof key);
    if (!pkey) return false;
    EVP_MD_CTX* ctx = EVP_MD_CTX_new();
    bool ok = ctx && EVP_DigestVerifyInit(ctx, nullptr, nullptr, nullptr, pkey) == 1 &&
              EVP_DigestVerify(ctx, reinterpret_cast<const unsigned char*>(signature.data()), signature.size(),
                               reinterpret_cast<const unsigned char*>(message.data()), message.size()) == 1;
    EVP_MD_CTX_free(ctx);
    EVP_PKEY_free(pkey);
    return ok;
}

std::string sha256Hex(const std::filesystem::path& file) {
    auto d = fileDigest(file, HashAlgorithm::Sha256);
    return d ? std::string(d->view()) : std::string{};
}

}  // namespace fdl::update

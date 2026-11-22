#include "fdl/net/Hls.hpp"

#include <climits>

#include <algorithm>
#include <chrono>
#include <cctype>
#include <map>
#include <numeric>
#include <sstream>

#include <openssl/evp.h>

#include "fdl/net/Http.hpp"

namespace fdl {

namespace {

constexpr std::size_t kMaxText = std::size_t{64} * 1024 * 1024;  // playlists and keys are small

std::string_view trim(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    return s;
}

bool startsWith(std::string_view s, std::string_view prefix) { return s.substr(0, prefix.size()) == prefix; }

// KEY=value,KEY="quoted, value",...
std::map<std::string, std::string> attributes(std::string_view s) {
    std::map<std::string, std::string> out;
    std::size_t i = 0;
    while (i < s.size()) {
        auto eq = s.find('=', i);
        if (eq == std::string_view::npos) break;
        std::string key(trim(s.substr(i, eq - i)));
        std::size_t j = eq + 1;
        std::string_view val;
        if (j < s.size() && s[j] == '"') {
            auto close = s.find('"', j + 1);
            if (close == std::string_view::npos) close = s.size();
            val = s.substr(j + 1, close - j - 1);
            j = s.find(',', close);
        } else {
            j = s.find(',', j);
            val = trim(s.substr(eq + 1, j == std::string_view::npos ? std::string_view::npos : j - eq - 1));
        }
        out[key] = std::string(val);
        i = j == std::string_view::npos ? s.size() : j + 1;
    }
    return out;
}

std::string attr(const std::map<std::string, std::string>& a, const char* key) {
    auto it = a.find(key);
    return it == a.end() ? std::string{} : it->second;
}

// "0x1A2B..." -> 16 bytes, right-aligned.
std::optional<std::array<std::uint8_t, 16>> parseIv(std::string_view s) {
    if (!startsWith(s, "0x") && !startsWith(s, "0X")) return std::nullopt;
    s.remove_prefix(2);
    if (s.empty() || s.size() > 32) return std::nullopt;
    std::array<std::uint8_t, 16> iv{};
    int pos = 31;  // nibble index from the right end
    for (auto it = s.rbegin(); it != s.rend(); ++it, --pos) {
        char c = static_cast<char>(std::tolower(static_cast<unsigned char>(*it)));
        int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
        if (v < 0) return std::nullopt;
        iv[pos / 2] |= static_cast<std::uint8_t>(pos % 2 ? v : v << 4);
    }
    return iv;
}

// Default IV: the segment's media sequence number, big-endian.
std::array<std::uint8_t, 16> sequenceIv(std::int64_t seq) {
    std::array<std::uint8_t, 16> iv{};
    for (int i = 0; i < 8; ++i) iv[15 - i] = static_cast<std::uint8_t>(static_cast<std::uint64_t>(seq) >> (8 * i));
    return iv;
}

// "<length>[@<offset>]"
std::pair<std::int64_t, std::optional<std::int64_t>> parseByteRange(std::string_view s) {
    auto at = s.find('@');
    std::int64_t len = std::stoll(std::string(s.substr(0, at)));
    if (at == std::string_view::npos) return {len, std::nullopt};
    return {len, std::stoll(std::string(s.substr(at + 1)))};
}

std::size_t appendCb(char* data, std::size_t size, std::size_t n, void* user) {
    auto* out = static_cast<std::string*>(user);
    if (out->size() + size * n > kMaxText) return 0;
    out->append(data, size * n);
    return size * n;
}

std::optional<std::string> getOnce(const DownloadRequest& req, const std::string& url, const std::string& userAgent,
                                   const std::string& proxy, std::string* effectiveUrl, std::string* error, bool* transient,
                                   const std::stop_token& stop) {
    CURL* h = curl_easy_init();
    abortOnStop(h, &stop);
    curl_slist* hdrs = applyCommonOptions(h, req, userAgent, proxy);
    std::string body;
    char err[CURL_ERROR_SIZE] = {};
    curl_easy_setopt(h, CURLOPT_URL, url.c_str());
    curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, appendCb);
    curl_easy_setopt(h, CURLOPT_WRITEDATA, &body);
    curl_easy_setopt(h, CURLOPT_ERRORBUFFER, err);
    curl_easy_setopt(h, CURLOPT_TIMEOUT, 120L);
    CURLcode rc = curl_easy_perform(h);
    long code = 0;
    curl_easy_getinfo(h, CURLINFO_RESPONSE_CODE, &code);
    *transient = code == 429 || code >= 500 || rc == CURLE_COULDNT_CONNECT || rc == CURLE_OPERATION_TIMEDOUT ||
                 rc == CURLE_GOT_NOTHING || rc == CURLE_RECV_ERROR || rc == CURLE_SEND_ERROR || rc == CURLE_PARTIAL_FILE;
    if (rc == CURLE_OK && effectiveUrl) {
        char* eff = nullptr;
        curl_easy_getinfo(h, CURLINFO_EFFECTIVE_URL, &eff);
        *effectiveUrl = eff ? eff : url;
    }
    curl_easy_cleanup(h);
    curl_slist_free_all(hdrs);
    if (rc != CURLE_OK) {
        if (error) *error = err[0] ? err : curl_easy_strerror(rc);
        return std::nullopt;
    }
    return body;
}

// Retries what a busy server or network hiccup causes (429/5xx, resets); 4xx fail at once.
std::optional<std::string> get(const DownloadRequest& req, const std::string& url, const std::string& userAgent,
                               const std::string& proxy, std::string* effectiveUrl, std::string* error,
                               const std::stop_token& stop) {
    for (int attempt = 0;; ++attempt) {
        bool transient = false;
        if (auto body = getOnce(req, url, userAgent, proxy, effectiveUrl, error, &transient, stop)) return body;
        if (!transient || attempt == 5) return std::nullopt;
        if (!sleepUnlessStopped(std::chrono::seconds(1 << attempt), stop)) {  // 1, 2, 4, 8, 16 s
            if (error) *error = "cancelled";
            return std::nullopt;
        }
    }
}

}  // namespace

double HlsPlaylist::duration() const {
    return std::accumulate(entries.begin(), entries.end(), 0.0, [](double d, const HlsEntry& e) { return d + e.duration; });
}

std::string resolveUrl(const std::string& base, const std::string& ref) {
    std::string out = ref;
    CURLU* u = curl_url();
    if (curl_url_set(u, CURLUPART_URL, base.c_str(), 0) == CURLUE_OK &&
        curl_url_set(u, CURLUPART_URL, ref.c_str(), 0) == CURLUE_OK) {  // relative to the URL already set
        char* s = nullptr;
        if (curl_url_get(u, CURLUPART_URL, &s, 0) == CURLUE_OK) {
            out = s;
            curl_free(s);
        }
    }
    curl_url_cleanup(u);
    return out;
}

std::optional<HlsPlaylist> parseHlsPlaylist(const std::string& text, const std::string& baseUrl, std::string* error) {
    auto fail = [&](std::string msg) -> std::optional<HlsPlaylist> {
        if (error) *error = std::move(msg);
        return std::nullopt;
    };
    HlsPlaylist pl;
    std::istringstream in(text);
    std::string raw;
    bool header = false;
    std::int64_t sequence = 0, segments = 0;
    std::optional<double> inf;  // pending #EXTINF
    std::optional<std::pair<std::int64_t, std::optional<std::int64_t>>> range;
    std::map<std::string, std::int64_t> rangeEnd;  // per URL: where an offset-less byte range continues
    int key = -1;
    std::optional<std::array<std::uint8_t, 16>> keyIv;
    std::optional<HlsVariant> variant;  // pending #EXT-X-STREAM-INF
    try {
        while (std::getline(in, raw)) {
            std::string_view line = trim(raw);
            if (line.empty()) continue;
            if (!header) {
                if (!startsWith(line, "#EXTM3U")) return fail("not an HLS playlist");
                header = true;
                continue;
            }
            if (line[0] != '#') {
                std::string url = resolveUrl(baseUrl, std::string(line));
                if (variant) {
                    variant->url = url;
                    pl.variants.push_back(*variant);
                    variant.reset();
                } else if (inf) {
                    HlsEntry e;
                    e.url = url;
                    e.duration = *inf;
                    if (range) {
                        e.length = range->first;
                        e.offset = range->second ? *range->second : rangeEnd[url];
                        rangeEnd[url] = e.offset + e.length;
                    }
                    e.key = key;
                    e.iv = keyIv ? *keyIv : sequenceIv(sequence + segments);
                    ++segments;
                    pl.entries.push_back(std::move(e));
                    inf.reset();
                    range.reset();
                }
                continue;
            }
            auto tag = [&](std::string_view name) { return startsWith(line, name) ? line.substr(name.size()) : std::string_view{}; };
            if (startsWith(line, "#EXT-X-STREAM-INF:")) {
                auto a = attributes(tag("#EXT-X-STREAM-INF:"));
                pl.master = true;
                variant = HlsVariant{};
                if (auto bw = attr(a, "BANDWIDTH"); !bw.empty()) variant->bandwidth = std::stoll(bw);
                variant->audioGroup = attr(a, "AUDIO");
            } else if (startsWith(line, "#EXT-X-MEDIA:")) {
                auto a = attributes(tag("#EXT-X-MEDIA:"));
                if (attr(a, "TYPE") == "AUDIO" && !attr(a, "URI").empty()) pl.audioGroupsWithUri.push_back(attr(a, "GROUP-ID"));
            } else if (startsWith(line, "#EXT-X-MEDIA-SEQUENCE:")) {
                sequence = std::stoll(std::string(tag("#EXT-X-MEDIA-SEQUENCE:")));
            } else if (startsWith(line, "#EXTINF:")) {
                auto v = tag("#EXTINF:");
                inf = std::stod(std::string(v.substr(0, v.find(','))));
            } else if (startsWith(line, "#EXT-X-BYTERANGE:")) {
                range = parseByteRange(tag("#EXT-X-BYTERANGE:"));
            } else if (startsWith(line, "#EXT-X-KEY:")) {
                auto a = attributes(tag("#EXT-X-KEY:"));
                auto method = attr(a, "METHOD");
                auto format = attr(a, "KEYFORMAT");
                if (method == "NONE") {
                    key = -1;
                    keyIv.reset();
                    continue;
                }
                if (method != "AES-128" || (!format.empty() && format != "identity"))
                    return fail("the stream is DRM-protected (" + method + "); it can't be downloaded");
                auto uri = attr(a, "URI");
                if (uri.empty()) return fail("malformed playlist: EXT-X-KEY without URI");
                uri = resolveUrl(baseUrl, uri);
                auto it = std::find(pl.keyUrls.begin(), pl.keyUrls.end(), uri);
                key = static_cast<int>(it - pl.keyUrls.begin());
                if (it == pl.keyUrls.end()) pl.keyUrls.push_back(uri);
                keyIv.reset();
                if (auto iv = attr(a, "IV"); !iv.empty()) {
                    keyIv = parseIv(iv);
                    if (!keyIv) return fail("malformed playlist: bad IV " + iv);
                }
            } else if (startsWith(line, "#EXT-X-MAP:")) {
                auto a = attributes(tag("#EXT-X-MAP:"));
                HlsEntry e;
                e.url = resolveUrl(baseUrl, attr(a, "URI"));
                if (auto br = attr(a, "BYTERANGE"); !br.empty()) {
                    auto [len, off] = parseByteRange(br);
                    e.length = len;
                    e.offset = off.value_or(0);
                }
                e.key = key;
                e.iv = keyIv ? *keyIv : sequenceIv(sequence + segments);
                pl.entries.push_back(std::move(e));
            } else if (line == "#EXT-X-ENDLIST") {
                pl.endList = true;
            }
        }
    } catch (const std::exception&) {  // stoll/stod on garbage
        return fail("malformed playlist");
    }
    if (!header) return fail("not an HLS playlist");
    if (pl.master ? pl.variants.empty() : pl.entries.empty()) return fail("the playlist is empty");
    return pl;
}

bool aes128Decrypt(std::string& data, const std::string& key, const std::array<std::uint8_t, 16>& iv) {
    if (key.size() != 16) return false;
    // In place (input and output are the same buffer, which OpenSSL allows for CBC): no second
    // copy of the fragment. EVP_DecryptUpdate holds the last block back for the padding check.
    if (data.size() > static_cast<std::size_t>(INT_MAX)) return false;
    EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
    unsigned char last[32];
    int n1 = 0, n2 = 0;
    auto* buf = reinterpret_cast<unsigned char*>(data.data());
    bool ok = ctx &&
              EVP_DecryptInit_ex(ctx, EVP_aes_128_cbc(), nullptr, reinterpret_cast<const unsigned char*>(key.data()), iv.data()) == 1 &&
              EVP_DecryptUpdate(ctx, buf, &n1, buf, static_cast<int>(data.size())) == 1 &&
              EVP_DecryptFinal_ex(ctx, last, &n2) == 1;
    EVP_CIPHER_CTX_free(ctx);
    if (!ok) return false;
    data.resize(static_cast<std::size_t>(n1));
    data.append(reinterpret_cast<const char*>(last), static_cast<std::size_t>(n2));
    return true;
}

std::optional<HlsStream> fetchHls(const DownloadRequest& req, const std::string& userAgent, const std::string& proxy,
                                  std::string* error, const std::stop_token& stop) {
    ensureCurlInit();
    std::string base;
    auto text = get(req, req.url, userAgent, proxy, &base, error, stop);
    if (!text) return std::nullopt;
    auto pl = parseHlsPlaylist(*text, base, error);
    if (!pl) return std::nullopt;
    std::int64_t bandwidth = 0;
    if (pl->master) {
        const auto& best = *std::max_element(pl->variants.begin(), pl->variants.end(),
                                             [](const auto& a, const auto& b) { return a.bandwidth < b.bandwidth; });
        const auto& groups = pl->audioGroupsWithUri;
        if (!best.audioGroup.empty() && std::find(groups.begin(), groups.end(), best.audioGroup) != groups.end()) {
            if (error) *error = "the audio is a separate stream; download the page as a video instead";
            return std::nullopt;
        }
        bandwidth = best.bandwidth;
        text = get(req, best.url, userAgent, proxy, &base, error, stop);
        if (!text) return std::nullopt;
        pl = parseHlsPlaylist(*text, base, error);
        if (!pl) return std::nullopt;
        if (pl->master) {
            if (error) *error = "malformed playlist: a variant is itself a master playlist";
            return std::nullopt;
        }
    }
    if (!pl->endList) {
        if (error) *error = "live streams are not supported";
        return std::nullopt;
    }
    HlsStream s{std::move(*pl), {}, bandwidth};
    for (const auto& url : s.playlist.keyUrls) {
        std::string err;
        auto k = get(req, url, userAgent, proxy, nullptr, &err, stop);
        if (!k || k->size() != 16) {
            if (error) *error = "cannot get the decryption key: " + (k ? "it is not 16 bytes" : err);
            return std::nullopt;
        }
        s.keys.push_back(std::move(*k));
    }
    return s;
}

}  // namespace fdl

#pragma once
// HLS (HTTP Live Streaming, .m3u8) support: playlist parsing, fetching and AES-128 segment
// decryption. The engine downloads a VOD media playlist's segments in parallel and joins
// them in playlist order into one file (MPEG-TS or fragmented MP4).
#include <array>
#include <cstdint>
#include <optional>
#include <stop_token>
#include <string>
#include <vector>

#include "fdl/model/Download.hpp"

namespace fdl {

// One resource to download, in output order: an init section (EXT-X-MAP) or a media segment.
struct HlsEntry {
    std::string url;
    std::int64_t offset = 0, length = -1;  // EXT-X-BYTERANGE; length -1 = the whole resource
    int key = -1;                          // index into HlsPlaylist::keyUrls, -1 = not encrypted
    std::array<std::uint8_t, 16> iv{};
    double duration = 0;                   // seconds; 0 for init sections
};

struct HlsVariant {
    std::string url;
    std::int64_t bandwidth = 0;
    std::string audioGroup;
};

struct HlsPlaylist {
    bool master = false;
    // Master playlist:
    std::vector<HlsVariant> variants;
    std::vector<std::string> audioGroupsWithUri;  // groups whose audio is a separate stream
    // Media playlist:
    std::vector<HlsEntry> entries;
    std::vector<std::string> keyUrls;             // AES-128 keys
    bool endList = false;                         // false = live (still growing)

    double duration() const;
};

// Parses a master or media playlist; relative URIs are resolved against `baseUrl`.
// Fails on non-playlists and on DRM / SAMPLE-AES encryption (not decryptable here).
std::optional<HlsPlaylist> parseHlsPlaylist(const std::string& text, const std::string& baseUrl,
                                            std::string* error = nullptr);

// RFC 3986 reference resolution ("../a.ts" against "https://h/x/y.m3u8").
std::string resolveUrl(const std::string& base, const std::string& ref);

// AES-128-CBC with PKCS#7 padding, in place. False on a wrong key length or bad padding.
bool aes128Decrypt(std::string& data, const std::string& key, const std::array<std::uint8_t, 16>& iv);

// A media playlist ready to download, with its keys fetched.
struct HlsStream {
    HlsPlaylist playlist;
    std::vector<std::string> keys;  // by HlsEntry::key
    std::int64_t bandwidth = 0;     // bits/s of the variant picked from a master playlist, 0 = unknown
};

// Blocking: fetches req.url (a master playlist picks its highest-bandwidth variant, as long
// as that variant's audio isn't a separate stream) and the AES keys. Gives up (error
// "cancelled") soon after `stop` is requested.
std::optional<HlsStream> fetchHls(const DownloadRequest& req, const std::string& userAgent,
                                  const std::string& proxy, std::string* error, const std::stop_token& stop = {});

}  // namespace fdl

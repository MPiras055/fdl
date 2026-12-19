#include "fdl/media/Media.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <set>

#include <nlohmann/json.hpp>

#include "fdl/net/Url.hpp"

namespace fdl {

namespace {

using nlohmann::json;

std::string str(const json& j, const char* key) {
    auto it = j.find(key);
    return it != j.end() && it->is_string() ? it->get<std::string>() : std::string{};
}

double num(const json& j, const char* key) {
    auto it = j.find(key);
    return it != j.end() && it->is_number() ? it->get<double>() : 0.0;
}

bool startsWith(const std::string& s, const char* prefix) { return s.rfind(prefix, 0) == 0; }

// Codec preference per container: compatibility first.
int videoCodecRank(const MediaFormat& f, bool mp4) {
    if (mp4) return startsWith(f.vcodec, "avc1") ? 2 : startsWith(f.vcodec, "av01") ? 1 : 0;
    return startsWith(f.vcodec, "vp9") || startsWith(f.vcodec, "vp09") ? 2 : startsWith(f.vcodec, "av01") ? 1 : 0;
}

// Higher is better.
// Plain files beat HLS (one request per fragment), which beats what only yt-dlp can fetch.
int protocolRank(const MediaFormat& f) { return f.direct() ? 2 : f.hls() ? 1 : 0; }

auto videoKey(const MediaFormat& f, bool mp4) {
    bool extOk = mp4 ? f.ext == "mp4" : f.ext == "webm";
    return std::make_tuple(protocolRank(f), extOk, videoCodecRank(f, mp4), f.fps, f.tbr);
}

auto audioKey(const MediaFormat& f, const std::string& preferExt) {
    bool drc = f.id.find("drc") != std::string::npos;  // YouTube's dynamic-range-compressed variants
    return std::make_tuple(protocolRank(f), f.languagePreference, !drc, f.ext == preferExt, f.abr);
}

// `language`: only that track, if the page has it.
const MediaFormat* bestAudio(const MediaInfo& info, const std::string& preferExt, const std::string& language = {}) {
    bool restrict = !language.empty() && std::any_of(info.formats.begin(), info.formats.end(), [&](const MediaFormat& f) {
        return f.hasAudio() && !f.hasVideo() && f.language == language;
    });
    const MediaFormat* best = nullptr;
    for (const auto& f : info.formats)
        if (f.hasAudio() && !f.hasVideo() && (!restrict || f.language == language) &&
            (!best || audioKey(f, preferExt) > audioKey(*best, preferExt)))
            best = &f;
    return best;
}

// Best format showing video at exactly `height` (video-only or progressive).
const MediaFormat* bestVideo(const MediaInfo& info, int height, bool mp4, bool requireExt) {
    const MediaFormat* best = nullptr;
    for (const auto& f : info.formats) {
        if (!f.hasVideo() || f.height != height) continue;
        if (requireExt && f.ext != (mp4 ? "mp4" : "webm")) continue;
        if (!best || videoKey(f, mp4) > videoKey(*best, mp4)) best = &f;
    }
    return best;
}

std::int64_t estimate(const MediaFormat& f, double duration) {
    if (f.filesize > 0) return f.filesize;
    if (f.tbr > 0 && duration > 0) return static_cast<std::int64_t>(f.tbr * 1000 / 8 * duration);
    return -1;
}

std::int64_t sum(std::int64_t a, std::int64_t b) { return a < 0 || b < 0 ? -1 : a + b; }

// Cuts a UTF-8 string to at most `max` bytes without splitting a character.
std::string truncateUtf8(std::string s, std::size_t max) {
    if (s.size() <= max) return s;
    std::size_t n = max;
    while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) --n;
    s.resize(n);
    return s;
}

}  // namespace

std::optional<PlaylistInfo> parsePlaylistJson(const std::string& text, std::string* error) {
    try {
        json j = json::parse(text);
        if (j.value("_type", std::string{}) != "playlist" || !j.contains("entries") || !j["entries"].is_array()) {
            if (error) *error = "not a playlist";
            return std::nullopt;
        }
        PlaylistInfo out;
        out.title = str(j, "title");
        for (const auto& e : j["entries"]) {
            if (!e.is_object()) continue;
            PlaylistEntry x;
            x.id = str(e, "id");
            x.title = str(e, "title");
            x.url = str(e, "url");
            if (x.url.empty() && !x.id.empty()) x.url = "https://www.youtube.com/watch?v=" + x.id;
            x.duration = num(e, "duration");
            if (auto t = e.find("thumbnails"); t != e.end() && t->is_array() && !t->empty() && t->front().is_object())
                x.thumbnail = str(t->front(), "url");
            // Deleted/private videos are listed under a placeholder title.
            x.available = !x.url.empty() && x.title != "[Private video]" && x.title != "[Deleted video]";
            out.entries.push_back(std::move(x));
        }
        if (out.entries.empty()) {
            if (error) *error = "the playlist is empty";
            return std::nullopt;
        }
        return out;
    } catch (const std::exception& e) {
        if (error) *error = std::string("cannot parse yt-dlp output: ") + e.what();
        return std::nullopt;
    }
}

std::optional<MediaInfo> parseYtdlpJson(const std::string& text, std::string* error) {
    try {
        json j = json::parse(text);
        if (j.value("_type", std::string{"video"}) == "playlist") {
            if (error) *error = "playlists are not supported; open a single video";
            return std::nullopt;
        }
        MediaInfo m;
        m.id = str(j, "id");
        m.title = str(j, "title");
        m.extractor = str(j, "extractor_key");
        m.webpageUrl = str(j, "webpage_url");
        m.thumbnail = str(j, "thumbnail");
        m.duration = num(j, "duration");
        auto parseFormat = [&](const json& f) {
            MediaFormat x;
            x.id = str(f, "format_id");
            x.ext = str(f, "ext");
            x.url = str(f, "url");
            x.vcodec = str(f, "vcodec");
            x.acodec = str(f, "acodec");
            x.protocol = str(f, "protocol");
            x.note = str(f, "format_note");
            x.language = str(f, "language");
            x.height = static_cast<int>(num(f, "height"));
            x.fps = static_cast<int>(num(f, "fps"));
            x.tbr = num(f, "tbr");
            x.abr = num(f, "abr");
            x.languagePreference = static_cast<int>(num(f, "language_preference"));
            double size = num(f, "filesize");
            if (size <= 0) size = num(f, "filesize_approx");
            x.filesize = size > 0 ? static_cast<std::int64_t>(size) : -1;
            if (auto d = f.find("downloader_options"); d != f.end() && d->is_object())
                x.chunkSize = static_cast<std::int64_t>(num(*d, "http_chunk_size"));
            if (auto h = f.find("http_headers"); h != f.end() && h->is_object())
                for (auto it = h->begin(); it != h->end(); ++it)
                    if (it.value().is_string()) x.headers.push_back(it.key() + ": " + it.value().get<std::string>());
            // yt-dlp serializes the cookies a stream needs like Set-Cookie headers:
            // "a=1; Domain=.x; Path=/; Secure; b=2; ...". Keep just the name=value pairs.
            if (auto c = str(f, "cookies"); !c.empty()) {
                static const std::set<std::string> attrs{"domain", "path", "expires", "max-age", "secure",
                                                         "httponly", "samesite", "version", "comment"};
                std::string out;
                std::size_t pos = 0;
                while (pos <= c.size()) {
                    auto end = c.find(';', pos);
                    auto part = c.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
                    pos = end == std::string::npos ? c.size() + 1 : end + 1;
                    while (!part.empty() && part.front() == ' ') part.erase(0, 1);
                    auto eq = part.find('=');
                    std::string key = part.substr(0, eq);
                    std::transform(key.begin(), key.end(), key.begin(), [](unsigned char ch) { return std::tolower(ch); });
                    if (eq == std::string::npos || attrs.count(key)) continue;
                    out += (out.empty() ? "" : "; ") + part;
                }
                x.cookies = out;
            }
            // Sites with a single progressive file sometimes omit codec fields.
            if (x.vcodec.empty() && x.acodec.empty() && x.height > 0) x.vcodec = x.acodec = "unknown";
            // HLS audio renditions (#EXT-X-MEDIA) come without an audio codec.
            if (x.vcodec == "none" && x.acodec.empty()) x.acodec = "unknown";
            return x;
        };
        // Per language the most usable file format; HLS subtitle playlists (yt-dlp can't
        // name their format: "unknown_video") are WebVTT by the HLS spec.
        if (auto subs = j.find("subtitles"); subs != j.end() && subs->is_object()) {
            static const std::vector<std::string> pref{"vtt", "srt", "ass", "ssa", "ttml"};
            for (auto it = subs->begin(); it != subs->end(); ++it) {
                if (it.key() == "live_chat" || !it.value().is_array()) continue;
                const json* pick = nullptr;
                std::size_t rank = pref.size() + 1;
                for (const auto& e : it.value()) {
                    if (str(e, "url").empty()) continue;
                    auto ext = str(e, "ext");
                    std::size_t r = std::find(pref.begin(), pref.end(), ext) - pref.begin();
                    bool hls = ext == "unknown_video" || ext == "m3u8" || str(e, "protocol").starts_with("m3u8");
                    if (hls) r = pref.size();  // fetchable, but only if nothing plain exists
                    if (r < rank) {
                        rank = r;
                        pick = &e;
                    }
                }
                if (!pick) continue;
                MediaSubtitle s;
                s.language = it.key();
                s.name = str(*pick, "name");
                s.url = str(*pick, "url");
                s.hls = rank == pref.size();
                s.ext = s.hls ? "vtt" : str(*pick, "ext");
                m.subtitles.push_back(std::move(s));
            }
        }
        if (auto fs = j.find("formats"); fs != j.end() && fs->is_array()) {
            for (const auto& f : *fs) {
                auto x = parseFormat(f);
                if (x.url.empty() || (!x.hasVideo() && !x.hasAudio())) continue;  // storyboards etc.
                m.formats.push_back(std::move(x));
            }
        } else if (j.contains("url")) {  // single-format extractors
            auto x = parseFormat(j);
            if (x.vcodec.empty() && x.acodec.empty()) x.vcodec = x.acodec = "unknown";
            m.formats.push_back(std::move(x));
        }
        if (m.formats.empty()) {
            if (error) *error = "no downloadable formats found";
            return std::nullopt;
        }
        return m;
    } catch (const std::exception& e) {
        if (error) *error = std::string("cannot parse yt-dlp output: ") + e.what();
        return std::nullopt;
    }
}

std::vector<MediaOption> mediaOptions(const MediaInfo& info) {
    std::vector<MediaOption> out;
    std::set<int, std::greater<>> heights;
    for (const auto& f : info.formats)
        if (f.hasVideo() && f.height > 0) heights.insert(f.height);

    for (int h : heights) {
        for (bool mp4 : {true, false}) {
            const MediaFormat* v = bestVideo(info, h, mp4, true);
            if (!v) continue;
            MediaOption o;
            o.id = "v" + std::to_string(h) + (mp4 ? "-mp4" : "-webm");
            o.kind = "video";
            o.height = h;
            o.label = std::to_string(h) + "p" + (v->fps > 30 ? std::to_string(v->fps) : "") + (mp4 ? " MP4" : " WebM");
            o.size = estimate(*v, info.duration);
            if (!v->hasAudio())
                if (const MediaFormat* a = bestAudio(info, mp4 ? "m4a" : "webm")) o.size = sum(o.size, estimate(*a, info.duration));
            out.push_back(o);
        }
    }
    if (heights.empty() || out.empty()) {
        // No height information (some sites): just offer "best".
        out.insert(out.begin(), MediaOption{"best", "Best quality", "video", -1, 0});
    }
    const MediaFormat* a = bestAudio(info, "m4a");
    bool anyAudio = a || std::any_of(info.formats.begin(), info.formats.end(), [](auto& f) { return f.hasAudio(); });
    if (anyAudio) {
        std::int64_t mp3 = info.duration > 0 ? static_cast<std::int64_t>(info.duration * 192000 / 8) : -1;
        out.push_back({"a-mp3", "MP3 audio", "audio", mp3, 0});
        out.push_back({"a-m4a", "M4A audio", "audio", a ? estimate(*a, info.duration) : mp3, 0});
    }
    return out;
}

std::vector<AudioTrack> audioTracks(const MediaInfo& info) {
    std::vector<AudioTrack> out;
    for (const auto& f : info.formats) {
        if (!f.hasAudio() || f.hasVideo()) continue;
        if (std::none_of(out.begin(), out.end(), [&](const AudioTrack& t) { return t.language == f.language; }))
            out.push_back({f.language, f.note});
    }
    return out;
}

std::string joinWebVtt(const std::string& segments) {
    std::string out;
    std::size_t pos = 0;
    bool header = false, skipping = false;
    while (pos < segments.size()) {
        auto end = segments.find('\n', pos);
        std::string_view line(segments.data() + pos, (end == std::string::npos ? segments.size() : end) - pos);
        pos = end == std::string::npos ? segments.size() : end + 1;
        if (line.starts_with("\xEF\xBB\xBF")) line.remove_prefix(3);  // BOM
        std::string_view bare = line.ends_with('\r') ? line.substr(0, line.size() - 1) : line;
        if (bare.starts_with("WEBVTT") && (bare.size() == 6 || bare[6] == ' ' || bare[6] == '\t')) {
            if (header) {  // a later segment's header block: drop it up to its blank line
                skipping = true;
                continue;
            }
            header = true;
        }
        if (skipping) {
            if (!bare.empty()) continue;
            skipping = false;
        }
        out.append(line);
        out += '\n';
    }
    return out;
}

namespace {

// "01:05.315" / "1:01:05.315" -> "00:01:05,315"; empty if it isn't a timestamp.
std::string srtTime(std::string_view t) {
    int parts[4] = {0, 0, 0, 0};  // h, m, s, ms
    std::vector<std::string_view> fields;
    std::size_t start = 0;
    for (std::size_t i = 0; i <= t.size(); ++i)
        if (i == t.size() || t[i] == ':') {
            fields.push_back(t.substr(start, i - start));
            start = i + 1;
        }
    if (fields.size() < 2 || fields.size() > 3) return {};
    auto secs = fields.back();
    auto dot = secs.find('.');
    if (dot == std::string_view::npos) return {};
    auto num = [](std::string_view s, int& out) {
        if (s.empty()) return false;
        out = 0;
        for (char c : s) {
            if (c < '0' || c > '9') return false;
            out = out * 10 + (c - '0');
        }
        return true;
    };
    bool ok = num(secs.substr(0, dot), parts[2]) && num(secs.substr(dot + 1), parts[3]);
    ok = ok && num(fields[fields.size() - 2], parts[1]);
    if (fields.size() == 3) ok = ok && num(fields[0], parts[0]);
    if (!ok) return {};
    char buf[32];
    std::snprintf(buf, sizeof buf, "%02d:%02d:%02d,%03d", parts[0], parts[1], parts[2], parts[3]);
    return buf;
}

// Drops VTT markup SRT doesn't know (<c.x>, <v Name>, <00:01.000>, <ruby>...).
std::string srtText(std::string_view line) {
    std::string out;
    for (std::size_t i = 0; i < line.size();) {
        if (line[i] != '<') {
            out += line[i++];
            continue;
        }
        auto close = line.find('>', i);
        if (close == std::string_view::npos) {
            out.append(line.substr(i));
            break;
        }
        auto tag = line.substr(i + 1, close - i - 1);
        if (tag == "i" || tag == "b" || tag == "u" || tag == "/i" || tag == "/b" || tag == "/u") out.append(line.substr(i, close - i + 1));
        i = close + 1;
    }
    for (auto [from, to] : {std::pair<std::string_view, std::string_view>{"&lt;", "<"}, {"&gt;", ">"}, {"&nbsp;", " "}, {"&amp;", "&"}})
        for (auto p = out.find(from); p != std::string::npos; p = out.find(from, p + to.size())) out.replace(p, from.size(), to);
    return out;
}

}  // namespace

std::string webVttToSrt(const std::string& vtt) {
    std::vector<std::string_view> lines;
    for (std::size_t pos = 0; pos <= vtt.size();) {
        auto end = vtt.find('\n', pos);
        if (end == std::string::npos) end = vtt.size();
        std::string_view l(vtt.data() + pos, end - pos);
        if (l.ends_with('\r')) l.remove_suffix(1);
        if (l.starts_with("\xEF\xBB\xBF")) l.remove_prefix(3);
        lines.push_back(l);
        pos = end + 1;
    }
    std::string out;
    int n = 0;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        auto arrow = lines[i].find("-->");
        if (arrow == std::string_view::npos) continue;  // header, NOTE/STYLE blocks, cue ids
        auto trim = [](std::string_view v) {
            auto b = v.find_first_not_of(" \t");
            return b == std::string_view::npos ? std::string_view{} : v.substr(b, v.find_last_not_of(" \t") - b + 1);
        };
        auto from = srtTime(trim(lines[i].substr(0, arrow)));
        auto rest = trim(lines[i].substr(arrow + 3));
        auto to = srtTime(rest.substr(0, rest.find_first_of(" \t")));  // cue settings follow
        if (from.empty() || to.empty()) continue;
        out += std::to_string(++n) + "\n" + from + " --> " + to + "\n";
        for (++i; i < lines.size() && !lines[i].empty(); ++i) out += srtText(lines[i]) + "\n";
        out += "\n";
    }
    return out;
}

std::optional<MediaSelection> selectMedia(const MediaInfo& info, const std::string& optionId,
                                          const std::string& audioLanguage) {
    MediaSelection sel;
    if (optionId == "a-mp3" || optionId == "a-m4a") {
        bool m4a = optionId == "a-m4a";
        const MediaFormat* a = bestAudio(info, m4a ? "m4a" : "", audioLanguage);
        if (!a) {  // audio only exists inside progressive files: take the smallest one
            for (const auto& f : info.formats)
                if (f.hasAudio() && (!a || estimate(f, info.duration) < estimate(*a, info.duration))) a = &f;
        }
        if (!a || !a->fetchable()) return std::nullopt;
        sel.audio = *a;
        sel.ext = m4a ? "m4a" : "mp3";
        sel.post = !m4a ? PostProcess::ToMp3 : (a->ext == "m4a" && !a->hasVideo() ? PostProcess::Remux : PostProcess::ToAac);
        return sel;
    }

    int height = 0;
    bool mp4 = true;
    if (optionId == "best") {
        for (const auto& f : info.formats) height = std::max(height, f.hasVideo() ? f.height : 0);
    } else if (optionId.size() > 1 && optionId[0] == 'v') {
        try {
            height = std::stoi(optionId.substr(1));
        } catch (...) {
            return std::nullopt;
        }
        mp4 = optionId.ends_with("-mp4");
    } else {
        return std::nullopt;
    }

    // Exact height if offered, else the closest below it, else the lowest above it.
    if (height > 0) {
        int below = 0, above = 0;
        for (const auto& f : info.formats) {
            if (!f.hasVideo() || f.height <= 0) continue;
            if (f.height <= height) below = std::max(below, f.height);
            else if (!above || f.height < above) above = f.height;
        }
        height = below ? below : above;
    }
    const MediaFormat* v = height > 0 ? bestVideo(info, height, mp4, false) : nullptr;
    if (!v) {  // no heights at all: best progressive/any video by bitrate
        for (const auto& f : info.formats)
            if (f.hasVideo() && (!v || videoKey(f, mp4) > videoKey(*v, mp4))) v = &f;
    }
    if (!v || !v->fetchable()) return std::nullopt;
    sel.video = *v;
    const MediaFormat* a = v->hasAudio() ? nullptr : bestAudio(info, mp4 ? "m4a" : "webm", audioLanguage);
    if (!a) {  // progressive, or video-only with no audio anywhere: save as is
        sel.ext = v->ext.empty() ? "mp4" : v->ext;
        sel.post = v->hls() ? PostProcess::Repack : PostProcess::None;
        return sel;
    }
    if (!a->fetchable()) return std::nullopt;
    sel.audio = *a;
    // yt-dlp calls HLS streams "mp4" whether they hold MPEG-TS or fragmented MP4; the
    // usual H.264/AAC content fits MP4 either way.
    bool mp4Audio = a->ext == "m4a" || (a->hls() && a->ext == "mp4");
    if (v->ext == "mp4" && mp4Audio) sel.ext = "mp4";
    else if (v->ext == "webm" && a->ext == "webm") sel.ext = "webm";
    else sel.ext = "mkv";  // mixed codecs: Matroska takes anything without re-encoding
    sel.post = PostProcess::Merge;
    return sel;
}

std::vector<std::string> ytdlpArgsFor(const std::string& optionId) {
    if (optionId == "a-mp3") return {"-f", "ba/b", "-x", "--audio-format", "mp3"};
    if (optionId == "a-m4a") return {"-f", "ba[ext=m4a]/ba/b", "-x", "--audio-format", "m4a"};
    if (optionId.size() > 1 && optionId[0] == 'v') {
        auto dash = optionId.find('-');
        std::string h = optionId.substr(1, dash - 1);
        bool mp4 = optionId.ends_with("-mp4");
        return {"-f", "bv*[height<=" + h + "]+ba/b[height<=" + h + "]", "-S",
                mp4 ? "ext:mp4:m4a" : "ext:webm:webm", "--merge-output-format", mp4 ? "mp4/mkv" : "webm/mkv"};
    }
    return {};
}

std::string stableMediaId(const std::string& id) { return id.substr(0, id.find_first_of("?&#")); }

std::string mediaFileName(const MediaInfo& info, const std::string& ext) {
    std::string title = sanitizeFileName(info.title);
    if (title.empty()) title = "video";
    title = truncateUtf8(title, 150);
    std::string id = sanitizeFileName(stableMediaId(info.id));
    if (id == title || id.size() > 64) id.clear();
    return title + (id.empty() ? "" : " [" + id + "]") + "." + ext;
}

}  // namespace fdl

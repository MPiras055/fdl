#pragma once
// Turns yt-dlp's `-J` output into downloadable streams: lists the quality/format choices a
// page offers and picks the concrete video/audio streams for one of them. fdl then
// downloads those streams itself (segmented files or HLS) and merges/converts them with ffmpeg.
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace fdl {

struct MediaFormat {
    std::string id, ext, url, vcodec, acodec, protocol, note, language;
    int height = 0;
    int fps = 0;
    double tbr = 0, abr = 0;          // kbit/s
    std::int64_t filesize = -1;       // exact or approximate, -1 unknown
    int languagePreference = 0;
    std::int64_t chunkSize = 0;       // yt-dlp's http_chunk_size hint (YouTube: 10 MiB)
    std::vector<std::string> headers; // "Name: value", as yt-dlp would send them
    std::string cookies;              // "a=b; c=d" for this stream (from yt-dlp's cookie jar)

    bool hasVideo() const { return !vcodec.empty() && vcodec != "none"; }
    bool hasAudio() const { return !acodec.empty() && acodec != "none"; }
    // Plain HTTP(S) file fdl can download with ranges.
    bool direct() const { return protocol == "https" || protocol == "http"; }
    // HLS media playlist: fdl fetches and joins its fragments.
    bool hls() const { return protocol == "m3u8_native" || protocol == "m3u8"; }
    bool fetchable() const { return direct() || hls(); }
};

// A subtitle track, saved as a separate file next to the video (never muxed in).
struct MediaSubtitle {
    std::string language;  // yt-dlp's key, e.g. "eng", "en-US", "ita-forced"
    std::string name;      // display name if the site gives one
    std::string ext;       // file extension to save as ("vtt", "srt", ...)
    std::string url;
    bool hls = false;      // `url` is an HLS playlist of WebVTT segments
};

struct MediaInfo {
    std::string id, title, extractor, webpageUrl, thumbnail;
    double duration = 0;  // seconds
    std::vector<MediaFormat> formats;
    std::vector<MediaSubtitle> subtitles;  // one (the most usable format) per language
};

std::optional<MediaInfo> parseYtdlpJson(const std::string& text, std::string* error = nullptr);

// One video of a playlist, as `--flat-playlist` lists it (nothing resolved yet).
struct PlaylistEntry {
    std::string id, title, url, thumbnail;
    double duration = 0;  // seconds, 0 = unknown
    bool available = true;  // private/deleted entries are listed but can't be downloaded
};
struct PlaylistInfo {
    std::string title;
    std::vector<PlaylistEntry> entries;
};
std::optional<PlaylistInfo> parsePlaylistJson(const std::string& text, std::string* error = nullptr);

// One entry of the quality menu. Ids: "best", "v<height>-mp4", "v<height>-webm", "a-mp3", "a-m4a".
struct MediaOption {
    std::string id, label;
    std::string kind;          // "video" | "audio"
    std::int64_t size = -1;    // estimate
    int height = 0;
};

std::vector<MediaOption> mediaOptions(const MediaInfo& info);

// The distinct audio languages on offer as separate streams (e.g. "ita", "eng"), in the
// site's order. Empty language = untagged. Fewer than two: nothing to choose.
struct AudioTrack {
    std::string language, note;
};
std::vector<AudioTrack> audioTracks(const MediaInfo& info);

enum class PostProcess {
    None,   // single file, already final
    Merge,  // video + audio -> container, stream copy
    Repack, // one HLS stream (MPEG-TS / fragmented MP4) -> container, stream copy
    Remux,  // audio stream copy into .m4a
    ToMp3,  // transcode audio
    ToAac,  // transcode audio into .m4a
};

struct MediaSelection {
    std::optional<MediaFormat> video;  // may also carry audio (progressive format)
    std::optional<MediaFormat> audio;
    std::string ext;                   // final container/file extension
    PostProcess post = PostProcess::None;
};

// Concrete streams for `optionId`, or nullopt if fdl can't fetch them all (e.g. DASH; then
// the page has to be downloaded by yt-dlp itself, see ytdlpArgsFor()). `audioLanguage`
// picks the audio track (see audioTracks()); empty or not offered = the best one.
std::optional<MediaSelection> selectMedia(const MediaInfo& info, const std::string& optionId,
                                          const std::string& audioLanguage = {});

// Joins the segments of a segmented WebVTT subtitle into one file: one header, all cues.
std::string joinWebVtt(const std::string& segments);

// WebVTT -> SubRip: numbered cues, "HH:MM:SS,mmm" times, no cue settings, only the
// <i>/<b>/<u> tags SRT players understand.
std::string webVttToSrt(const std::string& vtt);

// yt-dlp arguments that produce the same choice, for the yt-dlp fallback path.
std::vector<std::string> ytdlpArgsFor(const std::string& optionId);

// yt-dlp's id without what changes between visits: generic pages get the last URL segment
// as id, query (access tokens!) included ("246317?token=…" -> "246317").
std::string stableMediaId(const std::string& id);

// "<title> [<id>].<ext>", sanitized and length-limited.
std::string mediaFileName(const MediaInfo& info, const std::string& ext);

}  // namespace fdl

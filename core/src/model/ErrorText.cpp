#include "fdl/model/ErrorText.hpp"

#include <algorithm>
#include <cctype>

namespace fdl {

namespace {
std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}
}  // namespace

ErrorExplained explainError(const std::string& raw) {
    if (raw.empty()) return {};
    const std::string e = lower(raw);
    auto has = [&](const char* s) { return e.find(s) != std::string::npos; };
    auto detail = [&] { return " (" + raw + ")"; };

    if (has("links expired") || has("stream links"))
        return {"The video's links expired and fresh ones could not be fetched. Open the video page in the browser and "
                "download it again: fdl continues where it stopped." + detail(), false, true};
    if (has("ffmpeg is needed") || has("cannot start ffmpeg"))
        return {"fdl needs ffmpeg to join the video and audio, and it isn't installed. Install ffmpeg, then try again.", false, false};
    if (has("ffmpeg"))
        return {"Joining the video and audio failed. Starting the download again from scratch usually fixes it." + detail(), true, false};
    if (has("cannot rename") || has("cannot move the finished") || has("disappeared"))
        return {"The download finished but fdl could not put the file in its folder. Check that the folder still exists and "
                "has room, then start the download again." + detail(), true, false};
    if (has("disk write failed") || has("no space") || has("cannot reserve") || has("cannot open ") || has("cannot truncate") ||
        has("cannot create "))
        return {"Writing to the disk failed. Free some space or check the download folder, then start the download again." + detail(),
                true, false};
    if (has("decrypt") || has("decryption key"))
        return {"The stream is encrypted and fdl could not get its key. The link may have expired: open the video page again." +
                    detail(), false, false};
    if (has("403") || has("forbidden"))
        return {"The site refused the download (403). The link may have expired, or the site wants you signed in." + detail(), false, false};
    if (has("401"))
        return {"The site asks for a login (401). Sign in in the browser and download it again from there." + detail(), false, false};
    if (has("404") || has("410") || has("not found") || has("gone"))
        return {"The file is no longer on the server (404). It may have been removed or moved." + detail(), false, false};
    if (has("429") || has("too many requests"))
        return {"The site is limiting how fast fdl may download (429). Try again in a few minutes, or lower the number of connections." +
                    detail(), false, false};
    if (has("timed out") || has("timeout"))
        return {"The server stopped answering. Check your connection and try again." + detail(), false, false};
    if (has("resolve") || has("couldn't connect") || has("could not connect") || has("connection refused") || has("network"))
        return {"Could not reach the server. Check your internet connection and try again." + detail(), false, false};
    if (has("ssl") || has("certificate"))
        return {"The secure connection to the site failed (certificate problem)." + detail(), false, false};
    if (has("yt-dlp is not installed"))
        return {"yt-dlp is needed for video sites and isn't installed. Install it, then try again.", false, false};
    std::string text = raw;
    text[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(text[0])));
    return {text + (text.back() == '.' ? "" : "."), false, false};
}

}  // namespace fdl

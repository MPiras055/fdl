#pragma once
// What the user chose for earlier downloads, per "where from / what kind" key, so the
// app can tell when it already knows what to do (start at once) and when it doesn't (ask).
//
// Every download the user confirmed in a dialog is recorded: the folder if they changed it,
// whether they renamed the file, and for videos the quality, audio and subtitles. The
// verdict is "confident" when the last few choices for the key agree and none of them
// involved renaming (a name is per file: nothing to learn from it).
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json_fwd.hpp>

namespace fdl {

struct Choice {
    std::string dir;          // the folder, only if the user picked one other than the default ("" = default)
    bool renamed = false;     // the user typed their own file name
    std::string format;       // videos: quality/format id ("best", "v720-mp4", ...), else ""
    std::string audio;        // videos: audio language ("" = default)
    std::vector<std::string> subs;
    std::string subFormat;    // "vtt" | "srt" | ""
    std::int64_t at = 0;      // unix seconds
};

void to_json(nlohmann::json& j, const Choice& c);
void from_json(const nlohmann::json& j, Choice& c);

struct Verdict {
    bool confident = false;
    Choice choice;            // what to do when confident; the latest choice otherwise (a preselection)
    bool known = false;       // at least one earlier choice exists
};

class Habits {
public:
    static constexpr std::size_t kRecent = 3;     // how many choices must agree
    static constexpr std::size_t kPerKey = 6;     // kept per key
    static constexpr std::size_t kMaxKeys = 400;

    // "site:example.com" for a page/URL (www. and similar prefixes dropped).
    static std::string siteKey(std::string_view url);
    // "file:example.com|zip": downloads of one kind from one host ("" extension allowed).
    static std::string fileKey(std::string_view url);

    void record(const std::string& key, Choice c);
    // `keys` in order of preference: the first one with any history decides.
    Verdict judge(const std::vector<std::string>& keys) const;
    bool empty() const { return history_.empty(); }

    nlohmann::json toJson() const;
    static Habits fromJson(const nlohmann::json& j);

private:
    std::map<std::string, std::vector<Choice>> history_;  // oldest first
};

}  // namespace fdl

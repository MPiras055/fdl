#pragma once
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace fdl {

struct Url {
    std::string scheme;  // lower-case, e.g. "https"
    std::string host;
    int port = 0;        // 0 = scheme default
    std::string path;    // starts with '/', still percent-encoded
    std::string query;   // without '?'

    static std::optional<Url> parse(std::string_view text);
};

std::string percentDecode(std::string_view s);

// Last path segment of the URL, percent-decoded and sanitized. Empty if none.
std::string fileNameFromUrl(std::string_view url);

// Parses filename*=UTF-8''... (preferred) or filename="..." from a Content-Disposition value.
std::string fileNameFromContentDisposition(std::string_view header);

// Removes path separators, control characters and characters invalid on Windows.
std::string sanitizeFileName(std::string_view name);

// Returns `p` if it doesn't exist, else "name (1).ext", "name (2).ext", ...
std::filesystem::path uniquePath(const std::filesystem::path& p);

}  // namespace fdl

#pragma once
// Browser cookies (the JSON array chrome.cookies.getAll returns: domain, hostOnly, path,
// secure, expirationDate, name, value) as a Netscape cookies.txt, the format yt-dlp reads.
#include <string>

namespace fdl {

// Empty if there are no usable cookies.
std::string netscapeCookies(const std::string& cookiesJson);

}  // namespace fdl

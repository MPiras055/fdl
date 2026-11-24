#pragma once
#include <QTemporaryFile>

#include <memory>
#include <string>

namespace fdl {

// Writes browser cookies (JSON array as chrome.cookies.getAll returns them: domain, hostOnly,
// path, secure, expirationDate, name, value) as a Netscape cookies.txt for yt-dlp --cookies.
// The file is private to the user (0600) and deleted with the returned object.
// Returns nullptr if there are no cookies.
std::unique_ptr<QTemporaryFile> writeCookieFile(const std::string& cookiesJson);

// Deletes cookie files left behind by a previous run that didn't exit cleanly.
void removeStaleCookieFiles();

}  // namespace fdl

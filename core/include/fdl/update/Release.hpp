#pragma once
// Updates: what a GitHub release looks like and how to trust it. No network and no Qt here
// (the service downloads; this decides). A release is trusted when
//   1. its `SHA256SUMS` file carries a valid Ed25519 signature (`SHA256SUMS.sig`, raw 64 bytes)
//      made with the project's release key, whose public half is built into fdl, and
//   2. the downloaded file's SHA-256 is the one listed there.
// So a tampered or substituted download is rejected even if the hosting account were abused.
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json_fwd.hpp>

namespace fdl::update {

// Semantic version: "1.2.3", "v1.2.3-beta.1" (a leading "v" is accepted; build metadata ignored).
struct Version {
    int major = 0, minor = 0, patch = 0;
    std::string pre;  // "" for a final release
    bool operator==(const Version&) const = default;
};
[[nodiscard]] std::optional<Version> parseVersion(std::string_view text);
// Semver precedence: 1.0.0-rc.1 < 1.0.0, 1.9.0 < 1.10.0.
[[nodiscard]] bool isNewer(const Version& candidate, const Version& current);
[[nodiscard]] std::string toString(const Version& v);

struct Asset {
    std::string name, url;
    std::int64_t size = 0;
};

struct Release {
    std::string tag, notes, pageUrl;
    Version version;
    bool prerelease = false;
    std::vector<Asset> assets;
    [[nodiscard]] const Asset* find(std::string_view name) const;
};

// A response of GET /repos/<owner>/<repo>/releases/latest (or one element of /releases).
// nullopt for a draft, or when the tag is not a version.
[[nodiscard]] std::optional<Release> parseRelease(const nlohmann::json& j);

// "windows-x64", "linux-x86_64", "macos-arm64", ... : the part of release file names that says
// which machine they are for ("fdl-1.2.3-<platform>-setup.exe").
[[nodiscard]] std::string platformTag();
// The file this platform installs from: windows -> "-setup.exe", linux -> ".tar.gz", else "".
[[nodiscard]] const Asset* installerFor(const Release& r, std::string_view platform);

// Hex SHA-256 listed for `fileName` in the text of a SHA256SUMS file ("<hex>  <name>" lines).
[[nodiscard]] std::optional<std::string> checksumFor(std::string_view sums, std::string_view fileName);

// Ed25519: `publicKeyHex` is 64 hex digits, `signature` 64 raw bytes.
[[nodiscard]] bool verifySignature(std::string_view message, std::string_view signature, std::string_view publicKeyHex);

// Lowercase hex SHA-256 of a file; empty if unreadable.
[[nodiscard]] std::string sha256Hex(const std::filesystem::path& file);

}  // namespace fdl::update

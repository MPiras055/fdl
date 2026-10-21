#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string_view>

namespace fdl {

//Enum mapping
enum class HashAlgorithm : std::uint8_t {
    Md5,
    Sha1,
    Sha256,
    Sha512
};

// "md5", "sha1", "sha256", "sha512"
[[nodiscard]] std::string_view hashAlgorithmName(HashAlgorithm algo) noexcept;
// The reverse; nullopt for anything else.
[[nodiscard]] std::optional<HashAlgorithm> hashAlgorithmFromName(std::string_view name) noexcept;

// Fixed-capacity stack buffer sized for the largest supported hash (SHA-512 = 128 chars),
// plus a terminating NUL so c_str() is valid even then.
struct DigestHex {
    static constexpr std::size_t SHA512_MD_SIZE = 128;
    std::array<char, SHA512_MD_SIZE + 1> data{};
    std::uint8_t length{0};

    [[nodiscard]] constexpr std::string_view view() const noexcept {
        return {data.data(), length};
    }

    [[nodiscard]] constexpr const char* c_str() const noexcept {
        return data.data();
    }

    [[nodiscard]] constexpr bool empty() const noexcept {
        return length == 0;
    }

    [[nodiscard]] constexpr std::size_t size() const noexcept {
        return length;
    }

    constexpr bool operator==(const DigestHex& other) const noexcept {
        return view() == other.view();
    }

    constexpr bool operator==(std::string_view other) const noexcept {
        return view() == other;
    }
};

struct ChecksumSpec {
    HashAlgorithm algorithm;
    DigestHex hex;
};

/**
 * @brief: parse a string checksum into ChecksumSpec
 * 
 * @returns: nullopt if the checksum is not valid
 */
[[nodiscard]] std::optional<ChecksumSpec> parseChecksum(std::string_view text) noexcept;

/**
 * @brief: compute a file digest
 * @param done: if set, counts the bytes hashed so far
 * @returns: nullopt if the file can't be read or `cancel` became true
 */
[[nodiscard]] std::optional<DigestHex> fileDigest(
    const std::filesystem::path& file,
    HashAlgorithm algorithm,
    std::atomic<std::int64_t>* done = nullptr,
    const std::atomic<bool>* cancel = nullptr);

/**
 * @brief: compute a file digest (overload for std::string_view hash algorithm)
 */
[[nodiscard]] std::optional<DigestHex> fileDigest(
    const std::filesystem::path& file,
    std::string_view algorithm,
    std::atomic<std::int64_t>* done = nullptr,
    const std::atomic<bool>* cancel = nullptr);

}  // namespace fdl
#include "fdl/util/Checksum.hpp"

#include <array>
#include <cctype>
#include <cstdio>
#include <memory>
#include <string_view>

#include <openssl/evp.h>

namespace fdl {
namespace {

constexpr char kHexDigits[] = "0123456789abcdef";

const EVP_MD* getEvpMd(HashAlgorithm algo) noexcept {
    switch (algo) {
        case HashAlgorithm::Md5:    return EVP_md5();
        case HashAlgorithm::Sha1:   return EVP_sha1();
        case HashAlgorithm::Sha256: return EVP_sha256();
        case HashAlgorithm::Sha512: return EVP_sha512();
    }
    return nullptr;
}

// Hex length -> algorithm (each one's digest has a distinct size).
std::optional<HashAlgorithm> HashByDigestSize(std::size_t digestSize) noexcept {
    switch (digestSize) {
        case 32:  return HashAlgorithm::Md5;  
        case 40:  return HashAlgorithm::Sha1;   
        case 64:  return HashAlgorithm::Sha256;
        case 128: return HashAlgorithm::Sha512;
        default:  return std::nullopt;
    }
}

}  // namespace

std::string_view hashAlgorithmName(HashAlgorithm algo) noexcept {
    switch (algo) {
        case HashAlgorithm::Md5:    return "md5";
        case HashAlgorithm::Sha1:   return "sha1";
        case HashAlgorithm::Sha256: return "sha256";
        case HashAlgorithm::Sha512: return "sha512";
    }
    return {};
}

std::optional<HashAlgorithm> hashAlgorithmFromName(std::string_view name) noexcept {
    for (auto a : {HashAlgorithm::Md5, HashAlgorithm::Sha1, HashAlgorithm::Sha256, HashAlgorithm::Sha512})
        if (name == hashAlgorithmName(a)) return a;
    return std::nullopt;
}

std::optional<ChecksumSpec> parseChecksum(std::string_view text) noexcept {
    constexpr std::string_view kWhitespace = " \t\n\r\f\v";
    
    const auto start = text.find_first_not_of(kWhitespace);
    if (start == std::string_view::npos) return std::nullopt;
    
    const auto end = text.find_last_not_of(kWhitespace);
    
    // strip leading and trailing whitespaces
    text = text.substr(start, end - start + 1);

    // attempt to find the exact algorithm prefix (separator ':' or '=' exists)
    std::string_view algoPart;
    std::string_view hexPart = text;
    
    if (auto sep = text.find_first_of(":="); sep != std::string_view::npos) {
        algoPart = text.substr(0, sep);
        hexPart = text.substr(sep + 1);
    }

    // 3. Compact hex into a fixed buffer (strips internal spaces and normalizes lower-case)
    DigestHex digest;
    for (char c : hexPart) {
        if (std::isspace(static_cast<unsigned char>(c))) continue;
        
        auto uc = static_cast<unsigned char>(c);
        if (!std::isxdigit(uc)) return std::nullopt;

        if (digest.length >= digest.data.size()) return std::nullopt; // Exceeds max supported (128)
        digest.data[digest.length++] = static_cast<char>(std::tolower(uc));
    }

    const auto hashAlgo = HashByDigestSize(digest.length);
    if (!hashAlgo) return std::nullopt;  // not the length of any supported digest

    //4. parse the algorithm and check if it matches by digest size
    if (!algoPart.empty()) {
        std::array<char,16> cleanAlgoBuf{};
        std::size_t idx = 0;
        for (char c : algoPart) {
            if (c == '-') continue;
            if (idx < cleanAlgoBuf.max_size()) {
                cleanAlgoBuf[idx++] = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            } else {
                return std::nullopt;
            }
        }
        std::string_view cleanAlgo(cleanAlgoBuf.data(), idx);  // the characters written, not the buffer
        if (cleanAlgo != hashAlgorithmName(*hashAlgo)) return std::nullopt;
    }

    return ChecksumSpec{*hashAlgo, digest};
}

/**
 * @brief: computes a DigestHex from a filepath and a hash algorithm
 * @returns: the lower-case hex digest; std::nullopt if the file can't be read or the
 *           computation was cancelled
 */
std::optional<DigestHex> fileDigest(const std::filesystem::path& file,
                                    HashAlgorithm algorithm,
                                    std::atomic<std::int64_t>* done,
                                    const std::atomic<bool>* cancel) {
    const EVP_MD* md = getEvpMd(algorithm);
    if (!md) return std::nullopt;

    // Use C stdio with a 64KB stack buffer: avoids iostream overhead and 1MB heap buffer
#if defined(_WIN32)
    FILE* fp = _wfopen(file.c_str(), L"rb");
#else
    FILE* fp = std::fopen(file.c_str(), "rb");
#endif
    if (!fp) return std::nullopt;

    struct FileCloser {
        FILE* f;
        ~FileCloser() { if (f) std::fclose(f); }
    } closer{fp};

    std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> ctx(EVP_MD_CTX_new(), EVP_MD_CTX_free);
    if (!ctx || EVP_DigestInit_ex(ctx.get(), md, nullptr) != 1) {
        return std::nullopt;
    }

    // 64 KB fits neatly in L2 cache and minimizes TLB pressure
    constexpr std::size_t kBufferSize = static_cast<std::size_t>(1024 * 64);
    std::array<char, kBufferSize> buf;

    while (true) {
        if (cancel && cancel->load(std::memory_order_relaxed)) {
            return std::nullopt;
        }

        std::size_t bytesRead = std::fread(buf.data(), 1, buf.size(), fp);
        if (bytesRead > 0) {
            if (EVP_DigestUpdate(ctx.get(), buf.data(), bytesRead) != 1) {
                return std::nullopt;
            }
            if (done) {
                done->fetch_add(static_cast<std::int64_t>(bytesRead), std::memory_order_relaxed);
            }
        }

        if (bytesRead < buf.size()) {
            if (std::ferror(fp)) return std::nullopt;
            if (std::feof(fp)) break;
        }
    }

    std::array<unsigned char, EVP_MAX_MD_SIZE> mdValue{};
    unsigned int mdLen = 0;
    if (EVP_DigestFinal_ex(ctx.get(), mdValue.data(), &mdLen) != 1) {
        return std::nullopt;
    }

    // Format raw bytes into stack-allocated DigestHex (zero allocations)
    DigestHex hexResult;
    hexResult.length = static_cast<std::uint8_t>(mdLen * 2);
    for (std::size_t i = 0; i < mdLen; ++i) {
        hexResult.data[i * 2]     = kHexDigits[mdValue[i] >> 4];
        hexResult.data[i * 2 + 1] = kHexDigits[mdValue[i] & 0x0F];
    }

    return hexResult;
}

std::optional<DigestHex> fileDigest(const std::filesystem::path& file, std::string_view algorithm,
                                    std::atomic<std::int64_t>* done, const std::atomic<bool>* cancel) {
    auto algo = hashAlgorithmFromName(algorithm);
    if (!algo) return std::nullopt;
    return fileDigest(file, *algo, done, cancel);
}

}  // namespace fdl
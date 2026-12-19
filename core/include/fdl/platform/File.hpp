#pragma once
// Minimal positional-write file. Implemented per platform: platform/posix/File.cpp
// (pwrite) and platform/win32/File.cpp (overlapped WriteFile); preallocate() in
// platform/{linux,macos}/FileAlloc.cpp and platform/win32/File.cpp.
#include <cstdint>
#include <cstddef>
#include <filesystem>
#include <string>

namespace fdl {

class File {
public:
    File() = default;
    ~File() { close(); }
    File(const File&) = delete;
    File& operator=(const File&) = delete;

    bool open(const std::filesystem::path& p, std::string* err = nullptr);  // create or open r/w
    bool isOpen() const;
    bool writeAt(std::int64_t offset, const void* data, std::size_t len);
    bool resize(std::int64_t size);  // sets the file length (sparse where supported)
    // Reserves `size` bytes of disk and sets the length, so a full disk shows up now rather
    // than mid-download. Falls back to resize() where the filesystem can't reserve space.
    bool preallocate(std::int64_t size, std::string* err = nullptr);
    std::int64_t size() const;
    // Copies what the open file holds to `dest`. For when its name was deleted under it: the data
    // is still reachable through the handle (POSIX), so a long download need not be lost.
    bool saveCopy(const std::filesystem::path& dest);
    void close();

private:
    // A file descriptor (POSIX) or HANDLE (Windows), -1 when closed. Stored as
    // an integer so this header needs no OS includes.
    std::intptr_t h_ = -1;
};

}  // namespace fdl

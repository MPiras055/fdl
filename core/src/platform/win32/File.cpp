#include "fdl/platform/File.hpp"

#include <windows.h>

namespace fdl {

namespace {
HANDLE handle(std::intptr_t h) { return reinterpret_cast<HANDLE>(h); }
}  // namespace

bool File::open(const std::filesystem::path& p, std::string* err) {
    close();
    HANDLE h = CreateFileW(p.wstring().c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                           OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        if (err) *err = "cannot open " + p.string() + " (error " + std::to_string(GetLastError()) + ")";
        return false;
    }
    h_ = reinterpret_cast<std::intptr_t>(h);
    return true;
}

// Windows does not let an open file be deleted, so there is nothing to recover.
bool File::saveCopy(const std::filesystem::path&) { return false; }

bool File::isOpen() const { return h_ != -1; }

bool File::writeAt(std::int64_t offset, const void* data, std::size_t len) {
    auto* p = static_cast<const char*>(data);
    while (len > 0) {
        OVERLAPPED ov{};
        ov.Offset = static_cast<DWORD>(offset & 0xffffffff);
        ov.OffsetHigh = static_cast<DWORD>(offset >> 32);
        DWORD chunk = len > 0x40000000 ? 0x40000000 : static_cast<DWORD>(len), written = 0;
        if (!WriteFile(handle(h_), p, chunk, &written, &ov) || written == 0) return false;
        p += written;
        offset += written;
        len -= written;
    }
    return true;
}

bool File::resize(std::int64_t size) {
    FILE_END_OF_FILE_INFO info{};
    info.EndOfFile.QuadPart = size;
    return SetFileInformationByHandle(handle(h_), FileEndOfFileInfo, &info, sizeof info);
}

bool File::preallocate(std::int64_t size, std::string* err) {
    FILE_ALLOCATION_INFO alloc{};
    alloc.AllocationSize.QuadPart = size;
    if (!SetFileInformationByHandle(handle(h_), FileAllocationInfo, &alloc, sizeof alloc)) {
        if (GetLastError() == ERROR_DISK_FULL) {
            if (err) *err = "not enough disk space";
            return false;
        }
    }
    return resize(size);
}

std::int64_t File::size() const {
    LARGE_INTEGER li{};
    return GetFileSizeEx(handle(h_), &li) ? li.QuadPart : -1;
}

void File::close() {
    if (h_ != -1) CloseHandle(handle(h_));
    h_ = -1;
}

}  // namespace fdl

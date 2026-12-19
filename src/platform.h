#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winioctl.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace copy_commando {
namespace platform {

// Returns a long-path-safe filesystem path on Windows (\\?\ prefix for absolute paths).
inline std::filesystem::path make_long_path(const std::filesystem::path& p) {
#ifdef _WIN32
    std::error_code ec;
    auto abs = std::filesystem::weakly_canonical(p, ec);
    if (ec) {
        abs = std::filesystem::absolute(p, ec);
    }
    std::wstring ws = abs.wstring();
    if (ws.rfind(L"\\\\?\\", 0) == 0) {
        return abs;
    }
    if (ws.size() >= 2 && ws[0] == L'\\' && ws[1] == L'\\') {
        return std::filesystem::path(L"\\\\?\\UNC\\" + ws.substr(2));
    }
    if (ws.size() >= 2 && ws[1] == L':') {
        return std::filesystem::path(L"\\\\?\\" + ws);
    }
    return abs;
#else
    return p;
#endif
}

// Determines whether source and destination reside on the same physical disk/device.
// Returns true if same device (prefer synchronous copy), false if distinct (prefer async),
// or std::nullopt if undetermined.
inline std::optional<bool> is_same_physical_device(const std::filesystem::path& src,
                                                   const std::filesystem::path& dst) {
#ifdef _WIN32
    auto get_disk_number = [](const std::filesystem::path& p) -> std::optional<DWORD> {
        std::error_code ec;
        auto abs = std::filesystem::absolute(p, ec);
        if (ec) return std::nullopt;
        auto root = abs.root_name().wstring();
        if (root.size() < 2 || root[1] != L':') return std::nullopt;
        std::wstring vol = L"\\\\.\\" + root;
        HANDLE h = CreateFileW(vol.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE,
                               nullptr, OPEN_EXISTING, 0, nullptr);
        if (h == INVALID_HANDLE_VALUE) return std::nullopt;
        VOLUME_DISK_EXTENTS extents{};
        DWORD bytes = 0;
        BOOL ok = DeviceIoControl(h, IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS,
                                  nullptr, 0, &extents, sizeof(extents), &bytes, nullptr);
        CloseHandle(h);
        if (ok && extents.NumberOfDiskExtents >= 1) {
            return extents.Extents[0].DiskNumber;
        }
        return std::nullopt;
    };

    auto d1 = get_disk_number(src);
    auto d2 = get_disk_number(dst);
    if (d1.has_value() && d2.has_value()) {
        return *d1 == *d2;
    }
    // Fallback: compare root drive letters
    std::error_code ec;
    auto r1 = std::filesystem::absolute(src, ec).root_name();
    auto r2 = std::filesystem::absolute(dst, ec).root_name();
    if (!r1.empty() && !r2.empty()) {
        return r1 == r2;
    }
    return std::nullopt;
#else
    auto get_dev = [](std::filesystem::path p) -> std::optional<dev_t> {
        struct stat st {};
        while (!p.empty()) {
            if (::stat(p.c_str(), &st) == 0) {
                return st.st_dev;
            }
            auto parent = p.parent_path();
            if (parent == p) break;
            p = parent;
        }
        return std::nullopt;
    };

    auto d1 = get_dev(src);
    auto d2 = get_dev(dst);
    if (d1.has_value() && d2.has_value()) {
        return *d1 == *d2;
    }
    return std::nullopt;
#endif
}

// Preserves timestamps and file attributes/permissions from src to dst.
inline bool preserve_metadata(const std::filesystem::path& src,
                              const std::filesystem::path& dst) {
#ifdef _WIN32
    auto src_long = make_long_path(src);
    auto dst_long = make_long_path(dst);

    WIN32_FILE_ATTRIBUTE_DATA attr{};
    if (!GetFileAttributesExW(src_long.c_str(), GetFileExInfoStandard, &attr)) {
        return false;
    }

    DWORD flags = (attr.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                      ? FILE_FLAG_BACKUP_SEMANTICS
                      : FILE_ATTRIBUTE_NORMAL;
    HANDLE h = CreateFileW(dst_long.c_str(), FILE_WRITE_ATTRIBUTES,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                           OPEN_EXISTING, flags, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        SetFileTime(h, &attr.ftCreationTime, &attr.ftLastAccessTime, &attr.ftLastWriteTime);
        CloseHandle(h);
    }

    // Preserve standard non-readonly attributes (avoid locking out subsequent writes)
    DWORD mask = FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_ARCHIVE;
    DWORD new_attr = attr.dwFileAttributes & mask;
    if (new_attr != 0) {
        SetFileAttributesW(dst_long.c_str(), new_attr);
    }
    return true;
#else
    struct stat st {};
    if (::stat(src.c_str(), &st) != 0) {
        return false;
    }

    ::chmod(dst.c_str(), st.st_mode & 07777);

    struct timespec times[2];
#ifdef __APPLE__
    times[0] = st.st_atimespec;
    times[1] = st.st_mtimespec;
#else
    times[0] = st.st_atim;
    times[1] = st.st_mtim;
#endif
    ::utimensat(AT_FDCWD, dst.c_str(), times, 0);
    return true;
#endif
}

// Preallocates file size on disk when supported to reduce fragmentation.
inline void preallocate_file(FILE* fp, uint64_t size) {
    if (!fp || size == 0) return;
#ifdef _WIN32
    // Standard fseek/SetEndOfFile could be used, but std::FILE handles buffering cleanly.
    (void)size;
#elif defined(__APPLE__)
    int fd = ::fileno(fp);
    if (fd >= 0) {
        fstore_t store{};
        store.fst_flags = F_ALLOCATECONTIG;
        store.fst_posmode = F_PEOFPOSMODE;
        store.fst_offset = 0;
        store.fst_length = static_cast<off_t>(size);
        if (::fcntl(fd, F_PREALLOCATE, &store) == -1) {
            store.fst_flags = F_ALLOCATEALL;
            ::fcntl(fd, F_PREALLOCATE, &store);
        }
    }
#elif defined(__linux__)
    int fd = ::fileno(fp);
    if (fd >= 0) {
        ::posix_fallocate(fd, 0, static_cast<off_t>(size));
    }
#endif
}

} // namespace platform
} // namespace copy_commando

#include "platform.hpp"

#include <cstdlib>
#include <cstring>

#if defined(_WIN32)
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>
#include <cerrno>
#endif

namespace platform {

namespace {
constexpr size_t kAlignment = 4096; // safe superset of common sector/block sizes
}

#if defined(_WIN32)

namespace {
std::wstring to_wstring(const std::string& s) {
    if (s.empty()) return std::wstring();
    int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    std::wstring out(len, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, out.data(), len);
    out.resize(len - 1); // drop the embedded null terminator
    return out;
}
} // namespace

uint64_t available_bytes(const std::string& path) {
    ULARGE_INTEGER free_bytes{};
    if (!GetDiskFreeSpaceExW(to_wstring(path).c_str(), &free_bytes, nullptr, nullptr)) {
        return 0;
    }
    return free_bytes.QuadPart;
}

FileWriter::FileWriter(const std::string& path, bool want_direct)
    : handle_(nullptr), direct_io_(false), alignment_(kAlignment) {
    std::wstring wpath = to_wstring(path);

    if (want_direct) {
        HANDLE h = CreateFileW(wpath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                FILE_FLAG_NO_BUFFERING | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            handle_ = h;
            direct_io_ = true;
            return;
        }
    }

    HANDLE h = CreateFileW(wpath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                            FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        handle_ = h;
    }
}

FileWriter::~FileWriter() { close(); }

bool FileWriter::is_open() const { return handle_ != nullptr; }

bool FileWriter::write(const void* data, size_t bytes, bool& disk_full) {
    disk_full = false;
    const uint8_t* p = static_cast<const uint8_t*>(data);
    size_t remaining = bytes;
    while (remaining > 0) {
        DWORD chunk = static_cast<DWORD>(remaining > 0xFFFFFFFFu ? 0xFFFFFFFFu : remaining);
        DWORD written = 0;
        if (!WriteFile(static_cast<HANDLE>(handle_), p, chunk, &written, nullptr)) {
            DWORD err = GetLastError();
            if (err == ERROR_DISK_FULL || err == ERROR_HANDLE_DISK_FULL) {
                disk_full = true;
            }
            return false;
        }
        if (written == 0) return false;
        p += written;
        remaining -= written;
    }
    return true;
}

void FileWriter::flush() {
    if (handle_) FlushFileBuffers(static_cast<HANDLE>(handle_));
}

void FileWriter::close() {
    if (handle_) {
        CloseHandle(static_cast<HANDLE>(handle_));
        handle_ = nullptr;
    }
}

void* aligned_alloc_buffer(size_t bytes, size_t alignment) {
    return _aligned_malloc(bytes, alignment);
}

void aligned_free_buffer(void* ptr) { _aligned_free(ptr); }

bool delete_file(const std::string& path) {
    return DeleteFileW(to_wstring(path).c_str()) != 0;
}

bool ensure_directory(const std::string& path) {
    if (CreateDirectoryW(to_wstring(path).c_str(), nullptr)) return true;
    return GetLastError() == ERROR_ALREADY_EXISTS;
}

#else // POSIX

uint64_t available_bytes(const std::string& path) {
    struct statvfs st{};
    if (statvfs(path.c_str(), &st) != 0) return 0;
    return static_cast<uint64_t>(st.f_bavail) * st.f_frsize;
}

namespace {
int unbox_fd(void* h) { return static_cast<int>(reinterpret_cast<intptr_t>(h)); }
void* box_handle(int fd) { return reinterpret_cast<void*>(static_cast<intptr_t>(fd)); }
} // namespace

FileWriter::FileWriter(const std::string& path, bool want_direct)
    : handle_(box_handle(-1)), direct_io_(false), alignment_(kAlignment) {
    int flags = O_WRONLY | O_CREAT | O_TRUNC;
#if defined(O_DIRECT)
    if (want_direct) {
        int fd = open(path.c_str(), flags | O_DIRECT, 0644);
        if (fd >= 0) {
            handle_ = box_handle(fd);
            direct_io_ = true;
            return;
        }
    }
#else
    (void)want_direct;
#endif
    int fd = open(path.c_str(), flags, 0644);
    if (fd >= 0) {
        handle_ = box_handle(fd);
#if defined(__APPLE__)
        if (want_direct && fcntl(fd, F_NOCACHE, 1) == 0) direct_io_ = true;
#endif
    }
}

FileWriter::~FileWriter() { close(); }

bool FileWriter::is_open() const { return unbox_fd(handle_) >= 0; }

bool FileWriter::write(const void* data, size_t bytes, bool& disk_full) {
    disk_full = false;
    const uint8_t* p = static_cast<const uint8_t*>(data);
    size_t remaining = bytes;
    int fd = unbox_fd(handle_);
    while (remaining > 0) {
        ssize_t n = ::write(fd, p, remaining);
        if (n < 0) {
            if (errno == ENOSPC) disk_full = true;
            return false;
        }
        if (n == 0) return false;
        p += static_cast<size_t>(n);
        remaining -= static_cast<size_t>(n);
    }
    return true;
}

void FileWriter::flush() {
    int fd = unbox_fd(handle_);
    if (fd >= 0) fsync(fd);
}

void FileWriter::close() {
    int fd = unbox_fd(handle_);
    if (fd >= 0) {
        ::close(fd);
        handle_ = box_handle(-1);
    }
}

void* aligned_alloc_buffer(size_t bytes, size_t alignment) {
    void* ptr = nullptr;
    if (posix_memalign(&ptr, alignment, bytes) != 0) return nullptr;
    return ptr;
}

void aligned_free_buffer(void* ptr) { free(ptr); }

bool delete_file(const std::string& path) { return unlink(path.c_str()) == 0; }

bool ensure_directory(const std::string& path) {
    if (mkdir(path.c_str(), 0755) == 0) return true;
    return errno == EEXIST;
}

#endif

} // namespace platform

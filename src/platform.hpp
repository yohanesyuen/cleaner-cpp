#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

namespace platform {

// Bytes free on the volume containing `path` (the path's parent directory
// must exist).
uint64_t available_bytes(const std::string& path);

// Sequential-write file handle opened with the OS's "uncached/direct I/O"
// hint so large fills don't thrash the page cache. Falls back to buffered
// I/O automatically if direct I/O is rejected (e.g. on some filesystems).
class FileWriter {
public:
    FileWriter(const std::string& path, bool want_direct);
    ~FileWriter();

    FileWriter(const FileWriter&) = delete;
    FileWriter& operator=(const FileWriter&) = delete;

    bool is_open() const;
    bool used_direct_io() const { return direct_io_; }

    // Writes exactly `bytes` from `data`. Returns true on success; sets
    // `disk_full` and returns false if the write failed because the volume
    // ran out of space.
    bool write(const void* data, size_t bytes, bool& disk_full);

    void flush();
    void close();

    // Required alignment for buffers/sizes when direct I/O is active.
    // 1 when running in buffered mode.
    size_t required_alignment() const { return direct_io_ ? alignment_ : 1; }

private:
    void* handle_; // HANDLE on Windows, boxed int fd on POSIX
    bool direct_io_;
    size_t alignment_;
};

void* aligned_alloc_buffer(size_t bytes, size_t alignment);
void aligned_free_buffer(void* ptr);

bool delete_file(const std::string& path);

// Creates `path` as a directory if it doesn't already exist. Returns true
// if the directory exists (whether it was just created or already there).
bool ensure_directory(const std::string& path);

} // namespace platform

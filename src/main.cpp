#include "platform.hpp"
#include "rng.hpp"

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <future>
#include <string>

namespace {

std::atomic<bool> g_stop{false};

void on_sigint(int) { g_stop.store(true); }

struct Options {
    std::string target;            // directory or file path for the filler file
    uint64_t reserve_bytes = 256ull * 1024 * 1024; // stop when free space drops to this
    uint64_t max_bytes = 0;        // 0 = unlimited, otherwise hard cap on total written
    size_t buffer_bytes = 64ull * 1024 * 1024;
    bool buffered_io = false;      // force regular buffered I/O instead of direct I/O
    bool keep_file = false;        // keep the filler file after the run instead of deleting it
};

std::string human_bytes(double bytes) {
    static const char* units[] = {"B", "KB", "MB", "GB", "TB"};
    int unit = 0;
    while (bytes >= 1024.0 && unit < 4) {
        bytes /= 1024.0;
        ++unit;
    }
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.2f %s", bytes, units[unit]);
    return buf;
}

bool parse_uint(const char* s, uint64_t& out) {
    if (!s || !*s) return false;
    char* end = nullptr;
    unsigned long long v = std::strtoull(s, &end, 10);
    if (end == s) return false;
    out = v;
    return true;
}

bool parse_args(int argc, char** argv, Options& opt) {
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        auto next = [&](const char* name) -> const char* {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "Missing value for %s\n", name);
                return nullptr;
            }
            return argv[++i];
        };

        if (arg == "--target" || arg == "-t") {
            const char* v = next("--target");
            if (!v) return false;
            opt.target = v;
        } else if (arg == "--reserve-mb") {
            const char* v = next("--reserve-mb");
            uint64_t mb = 0;
            if (!v || !parse_uint(v, mb)) return false;
            opt.reserve_bytes = mb * 1024ull * 1024;
        } else if (arg == "--max-mb") {
            const char* v = next("--max-mb");
            uint64_t mb = 0;
            if (!v || !parse_uint(v, mb)) return false;
            opt.max_bytes = mb * 1024ull * 1024;
        } else if (arg == "--buffer-mb") {
            const char* v = next("--buffer-mb");
            uint64_t mb = 0;
            if (!v || !parse_uint(v, mb)) return false;
            opt.buffer_bytes = static_cast<size_t>(mb * 1024ull * 1024);
        } else if (arg == "--buffered") {
            opt.buffered_io = true;
        } else if (arg == "--keep") {
            opt.keep_file = true;
        } else if (arg == "--help" || arg == "-h") {
            return false;
        } else {
            std::fprintf(stderr, "Unknown argument: %s\n", arg.c_str());
            return false;
        }
    }
    return !opt.target.empty();
}

void print_usage(const char* prog) {
    std::fprintf(stderr,
        "Usage: %s --target <dir-or-file> [options]\n"
        "\n"
        "Floods a file with random bytes until the target volume is full.\n"
        "\n"
        "Options:\n"
        "  --target, -t <path>   Directory to fill; filler.dat is created inside it. Required.\n"
        "  --reserve-mb <N>      Stop once free space drops to N MB (default 256).\n"
        "  --max-mb <N>          Hard cap on total bytes written (default: unlimited).\n"
        "  --buffer-mb <N>       Write chunk size in MB (default 64).\n"
        "  --buffered            Use regular buffered I/O instead of direct/uncached I/O.\n"
        "  --keep                Keep the filler file after the run (default: delete it).\n",
        prog);
}

} // namespace

int main(int argc, char** argv) {
    Options opt;
    if (!parse_args(argc, argv, opt)) {
        print_usage(argv[0]);
        return 1;
    }

    std::signal(SIGINT, on_sigint);
#if defined(SIGTERM)
    std::signal(SIGTERM, on_sigint);
#endif

    if (!platform::ensure_directory(opt.target)) {
        std::fprintf(stderr, "Failed to create target directory '%s'.\n", opt.target.c_str());
        return 1;
    }

    char sep = (!opt.target.empty() && opt.target.back() == '/') ? '/' : '\\';
    std::string file_path = opt.target;
    if (!file_path.empty() && file_path.back() != '/' && file_path.back() != '\\') {
        file_path += sep;
    }
    file_path += "filler.dat";

    platform::FileWriter writer(file_path, !opt.buffered_io);
    if (!writer.is_open()) {
        std::fprintf(stderr, "Failed to open '%s' for writing.\n", file_path.c_str());
        return 1;
    }
    std::printf("Writing to %s (%s I/O)\n", file_path.c_str(),
                writer.used_direct_io() ? "direct" : "buffered");

    size_t alignment = writer.required_alignment();
    size_t buffer_bytes = (opt.buffer_bytes + alignment - 1) / alignment * alignment;

    void* raw_a = platform::aligned_alloc_buffer(buffer_bytes, alignment);
    void* raw_b = platform::aligned_alloc_buffer(buffer_bytes, alignment);
    if (!raw_a || !raw_b) {
        std::fprintf(stderr, "Failed to allocate %zu-byte write buffers.\n", buffer_bytes);
        return 1;
    }

    rng::Generator gen;
    auto fill_words = [&](void* buf, size_t bytes) {
        gen.fill(static_cast<uint64_t*>(buf), bytes / sizeof(uint64_t));
    };

    uint64_t total_written = 0;
    auto run_start = std::chrono::steady_clock::now();
    auto last_report = run_start;
    uint64_t written_since_report = 0;
    bool disk_full = false;
    const char* stop_reason = "stopped";

    void* cur = raw_a;
    void* next = raw_b;
    fill_words(cur, buffer_bytes);
    std::future<void> next_fill = std::async(std::launch::async, [&]() { fill_words(next, buffer_bytes); });

    while (!g_stop.load()) {
        uint64_t avail = platform::available_bytes(opt.target);
        if (avail <= opt.reserve_bytes) {
            stop_reason = "target volume reached the reserve threshold";
            break;
        }

        uint64_t chunk = buffer_bytes;
        uint64_t headroom = avail - opt.reserve_bytes;
        if (chunk > headroom) chunk = headroom - (headroom % alignment);
        if (opt.max_bytes > 0 && total_written + chunk > opt.max_bytes) {
            chunk = opt.max_bytes - total_written;
            chunk -= chunk % alignment;
        }
        if (chunk == 0) {
            stop_reason = opt.max_bytes > 0 ? "max-mb cap reached" : "no space left to write";
            break;
        }

        bool wrote_ok = writer.write(cur, static_cast<size_t>(chunk), disk_full);
        next_fill.wait();
        std::swap(cur, next);
        if (wrote_ok) {
            next_fill = std::async(std::launch::async, [&]() { fill_words(next, buffer_bytes); });
        }

        if (!wrote_ok) {
            stop_reason = disk_full ? "disk full" : "write error";
            break;
        }

        total_written += chunk;
        written_since_report += chunk;

        auto now = std::chrono::steady_clock::now();
        double elapsed = std::chrono::duration<double>(now - last_report).count();
        if (elapsed >= 0.5) {
            double speed = written_since_report / elapsed;
            std::printf("\r%s written, %s/s          ", human_bytes(static_cast<double>(total_written)).c_str(),
                        human_bytes(speed).c_str());
            std::fflush(stdout);
            last_report = now;
            written_since_report = 0;
        }

        if (opt.max_bytes > 0 && total_written >= opt.max_bytes) {
            stop_reason = "max-mb cap reached";
            break;
        }
    }

    if (g_stop.load()) stop_reason = "interrupted";

    writer.flush();
    writer.close();
    platform::aligned_free_buffer(raw_a);
    platform::aligned_free_buffer(raw_b);

    double total_elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - run_start).count();
    double avg_speed = total_elapsed > 0 ? total_written / total_elapsed : 0;
    std::printf("\nDone: %s (%s in %.1fs, avg %s/s)\n", stop_reason,
                human_bytes(static_cast<double>(total_written)).c_str(), total_elapsed,
                human_bytes(avg_speed).c_str());

    if (!opt.keep_file) {
        platform::delete_file(file_path);
        std::printf("Removed %s\n", file_path.c_str());
    }

    return 0;
}

#include "copy_engine.h"

#include <chrono>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

constexpr const char* kVersion = "1.0.0";

std::string format_bytes(uint64_t bytes) {
    const char* units[] = {"B", "KB", "MB", "GB", "TB"};
    double val = static_cast<double>(bytes);
    int unit = 0;
    while (val >= 1024.0 && unit < 4) {
        val /= 1024.0;
        ++unit;
    }
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(unit == 0 ? 0 : 2) << val << " " << units[unit];
    return oss.str();
}

void print_usage(const char* prog) {
    std::cout << "copy-commando v" << kVersion << " - Fast cross-platform file copy utility\n"
              << "Usage:\n"
              << "  " << prog << " [options] <source> <destination>\n\n"
              << "Options:\n"
              << "  -m, --mode <auto|sync|async>          Copy mode (default: auto)\n"
              << "  -v, --verify                          Verify copied files using CRC32\n"
              << "  -e, --on-exist <overwrite|skip|rename> Collision policy (default: overwrite)\n"
              << "  -b, --buffer <KB>                     Read/write buffer size in KB (default: 64)\n"
              << "  -q, --quiet                           Suppress progress output\n"
              << "  -h, --help                            Show this help message\n"
              << "      --version                         Show version information\n";
}

} // namespace

int main(int argc, char* argv[]) {
    using namespace copy_commando;

    CopyOptions options;
    std::vector<std::string> positional;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "-h" || arg == "--help") {
            print_usage(argv[0]);
            return 0;
        } else if (arg == "--version") {
            std::cout << "copy-commando " << kVersion << "\n";
            return 0;
        } else if (arg == "-v" || arg == "--verify") {
            options.verify_crc32 = true;
        } else if (arg == "-q" || arg == "--quiet") {
            options.quiet = true;
        } else if ((arg == "-m" || arg == "--mode") && i + 1 < argc) {
            std::string val = argv[++i];
            if (val == "auto") {
                options.mode = CopyMode::Auto;
            } else if (val == "sync") {
                options.mode = CopyMode::Sync;
            } else if (val == "async") {
                options.mode = CopyMode::Async;
            } else {
                std::cerr << "Error: Invalid mode '" << val << "'. Use auto, sync, or async.\n";
                return 1;
            }
        } else if ((arg == "-e" || arg == "--on-exist") && i + 1 < argc) {
            std::string val = argv[++i];
            if (val == "overwrite") {
                options.on_exist = ExistPolicy::Overwrite;
            } else if (val == "skip") {
                options.on_exist = ExistPolicy::Skip;
            } else if (val == "rename") {
                options.on_exist = ExistPolicy::Rename;
            } else {
                std::cerr << "Error: Invalid on-exist policy '" << val
                          << "'. Use overwrite, skip, or rename.\n";
                return 1;
            }
        } else if ((arg == "-b" || arg == "--buffer") && i + 1 < argc) {
            int kb = std::atoi(argv[++i]);
            if (kb < 4 || kb > 65536) {
                std::cerr << "Error: Buffer size must be between 4 and 65536 KB.\n";
                return 1;
            }
            options.buffer_size_bytes = static_cast<size_t>(kb) * 1024;
        } else if (!arg.empty() && arg[0] == '-') {
            std::cerr << "Error: Unknown option '" << arg << "'. Use --help for usage.\n";
            return 1;
        } else {
            positional.push_back(arg);
        }
    }

    if (positional.size() != 2) {
        print_usage(argv[0]);
        return 1;
    }

    try {
        CopyEngine engine(options);
        engine.prepare(positional[0], positional[1]);

        const auto& prep = engine.stats();
        if (!options.quiet) {
            std::cout << "Source:      " << positional[0] << "\n"
                      << "Destination: " << positional[1] << "\n"
                      << "Mode:        " << (prep.used_async ? "asynchronous" : "synchronous")
                      << (options.mode == CopyMode::Auto ? " (auto)" : "") << "\n"
                      << "Items:       " << prep.total_files << " file(s), "
                      << prep.total_dirs << " folder(s), "
                      << format_bytes(prep.total_bytes) << "\n";
        }

        auto start_time = std::chrono::steady_clock::now();
        auto last_print = start_time;

        ProgressCallback cb = nullptr;
        if (!options.quiet) {
            cb = [&](uint64_t written, uint64_t total, uint64_t done, uint64_t total_files,
                     const std::string& current_file) {
                auto now = std::chrono::steady_clock::now();
                auto elapsed_ms =
                    std::chrono::duration<double, std::milli>(now - last_print).count();
                if (elapsed_ms < 100.0 && done < total_files) {
                    return;
                }
                last_print = now;
                double pct = total > 0 ? (100.0 * static_cast<double>(written) / total) : 100.0;
                double sec = std::chrono::duration<double>(now - start_time).count();
                double mbps = sec > 0.0 ? (static_cast<double>(written) / (1024.0 * 1024.0)) / sec : 0.0;
                std::cout << "\r[" << std::fixed << std::setprecision(1) << pct << "%] "
                          << done << "/" << total_files << " files | "
                          << std::setprecision(1) << mbps << " MB/s | "
                          << current_file << "          " << std::flush;
            };
        }

        CopyStats stats = engine.execute(cb);

        if (!options.quiet) {
            double copy_sec = stats.copy_ms / 1000.0;
            double mbps = copy_sec > 0.0
                              ? (static_cast<double>(stats.bytes_written) / (1024.0 * 1024.0)) / copy_sec
                              : 0.0;
            std::cout << "\nDone in " << std::fixed << std::setprecision(2) << copy_sec
                      << "s (" << mbps << " MB/s) | Copied: " << stats.copied_files
                      << ", Skipped: " << stats.skipped_files
                      << ", Failed: " << stats.failed_files;
            if (options.verify_crc32) {
                std::cout << " | CRC32 verify: " << std::setprecision(2)
                          << (stats.verify_ms / 1000.0) << "s, mismatches: "
                          << stats.crc_mismatches;
            }
            std::cout << "\n";
        }

        for (const auto& item : engine.items()) {
            if (item.failed) {
                std::cerr << "FAILED: " << item.source.string() << " -> " << item.dest.string()
                          << " (" << item.error << ")\n";
            }
        }

        return stats.failed_files == 0 ? 0 : 2;
    } catch (const std::exception& ex) {
        std::cerr << "Error: " << ex.what() << "\n";
        return 1;
    }
}

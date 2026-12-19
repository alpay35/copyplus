#include "copy_engine.h"
#include "shell_integration.h"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

constexpr const char* kVersion = "2.1.1";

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
    std::cout << "copy-commando v" << kVersion << " - Fast cross-platform TeraCopy-style file copy utility\n"
              << "Usage:\n"
              << "  " << prog << " [options] <source...> <destination>\n\n"
              << "Options:\n"
              << "  -M, --move                               Move files instead of copying\n"
              << "  -m, --mode <auto|sync|async>             Copy mode (default: auto)\n"
              << "  -v, --verify [crc32|sha256]              Verify copied files (default: crc32)\n"
              << "  -e, --on-exist <overwrite|newer|skip|rename>\n"
              << "                                           Collision policy (default: overwrite)\n"
              << "  -b, --buffer <KB>                        Read/write buffer size in KB (default: 64)\n"
              << "  -r, --report <path>                      Export transfer report (.csv or .txt)\n"
              << "  -q, --quiet                              Suppress progress output\n"
              << "      --install-context-menu               Install OS right-click menu\n"
              << "      --uninstall-context-menu             Remove OS right-click menu\n"
              << "  -h, --help                               Show this help message\n"
              << "      --version                            Show version information\n";
}

} // namespace

int main(int argc, char* argv[]) {
    using namespace copy_commando;

    CopyOptions options;
    std::string report_path;
    std::vector<std::string> positional;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "-h" || arg == "--help") {
            print_usage(argv[0]);
            return 0;
        } else if (arg == "--version") {
            std::cout << "copy-commando " << kVersion << "\n";
            return 0;
        } else if (arg == "--install-context-menu") {
            auto gui_path = shell::current_executable_path().parent_path();
#ifdef _WIN32
            gui_path /= "copy-commando-gui.exe";
#else
            gui_path /= "copy-commando-gui";
#endif
            auto res = shell::install_context_menu(std::filesystem::exists(gui_path) ? gui_path : std::filesystem::path{});
            std::cout << res.message << "\n";
            return res.ok ? 0 : 1;
        } else if (arg == "--uninstall-context-menu") {
            auto res = shell::uninstall_context_menu();
            std::cout << res.message << "\n";
            return res.ok ? 0 : 1;
        } else if (arg == "-M" || arg == "--move") {
            options.operation = Operation::Move;
        } else if (arg == "-v" || arg == "--verify") {
            if (i + 1 < argc) {
                std::string next = argv[i + 1];
                if (next == "crc32") {
                    options.verify = VerifyAlgorithm::CRC32;
                    ++i;
                    continue;
                } else if (next == "sha256") {
                    options.verify = VerifyAlgorithm::SHA256;
                    ++i;
                    continue;
                }
            }
            options.verify = VerifyAlgorithm::CRC32;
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
            } else if (val == "newer") {
                options.on_exist = ExistPolicy::OverwriteIfNewer;
            } else if (val == "skip") {
                options.on_exist = ExistPolicy::Skip;
            } else if (val == "rename") {
                options.on_exist = ExistPolicy::Rename;
            } else {
                std::cerr << "Error: Invalid on-exist policy '" << val
                          << "'. Use overwrite, newer, skip, or rename.\n";
                return 1;
            }
        } else if ((arg == "-b" || arg == "--buffer") && i + 1 < argc) {
            int kb = std::atoi(argv[++i]);
            if (kb < 4 || kb > 65536) {
                std::cerr << "Error: Buffer size must be between 4 and 65536 KB.\n";
                return 1;
            }
            options.buffer_size_bytes = static_cast<size_t>(kb) * 1024;
        } else if ((arg == "-r" || arg == "--report") && i + 1 < argc) {
            report_path = argv[++i];
        } else if (!arg.empty() && arg[0] == '-') {
            std::cerr << "Error: Unknown option '" << arg << "'. Use --help for usage.\n";
            return 1;
        } else {
            positional.push_back(arg);
        }
    }

    if (positional.size() < 2) {
        print_usage(argv[0]);
        return 1;
    }

    std::vector<std::filesystem::path> sources;
    for (size_t i = 0; i + 1 < positional.size(); ++i) {
        sources.emplace_back(positional[i]);
    }
    std::filesystem::path destination = positional.back();

    try {
        CopyEngine engine(options);
        engine.prepare_multi(sources, destination);

        const auto& prep = engine.stats();
        if (!options.quiet) {
            std::cout << "Operation:   "
                      << (options.operation == Operation::Move ? "MOVE" : "COPY") << "\n"
                      << "Sources:     " << sources.size() << " item(s)\n"
                      << "Destination: " << destination.string() << "\n"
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
            cb = [&](const ProgressSnapshot& snap) {
                auto now = std::chrono::steady_clock::now();
                auto elapsed_ms =
                    std::chrono::duration<double, std::milli>(now - last_print).count();
                if (elapsed_ms < 100.0 && snap.files_done < snap.total_files) {
                    return;
                }
                last_print = now;
                double pct = snap.total_bytes > 0
                                 ? (100.0 * static_cast<double>(snap.bytes_written) / snap.total_bytes)
                                 : 100.0;
                double sec = std::chrono::duration<double>(now - start_time).count();
                double mbps = sec > 0.0
                                  ? (static_cast<double>(snap.bytes_written) / (1024.0 * 1024.0)) / sec
                                  : 0.0;
                std::cout << "\r[" << std::fixed << std::setprecision(1) << pct << "%] "
                          << snap.phase << " " << snap.files_done << "/" << snap.total_files
                          << " files | " << std::setprecision(1) << mbps << " MB/s | "
                          << snap.current_file << "          " << std::flush;
            };
        }

        CopyStats stats = engine.execute(cb);

        if (!report_path.empty()) {
            bool is_csv = report_path.size() >= 4 &&
                          report_path.substr(report_path.size() - 4) == ".csv";
            engine.export_report(report_path, is_csv);
        }

        if (!options.quiet) {
            double copy_sec = stats.copy_ms / 1000.0;
            double mbps = copy_sec > 0.0
                              ? (static_cast<double>(stats.bytes_written) / (1024.0 * 1024.0)) / copy_sec
                              : 0.0;
            std::cout << "\nDone in " << std::fixed << std::setprecision(2) << copy_sec
                      << "s (" << mbps << " MB/s) | Copied: " << stats.copied_files
                      << ", Skipped: " << stats.skipped_files
                      << ", Failed: " << stats.failed_files;
            if (options.verify != VerifyAlgorithm::None) {
                std::cout << " | Verify ("
                          << (options.verify == VerifyAlgorithm::SHA256 ? "SHA-256" : "CRC32")
                          << "): " << std::setprecision(2) << (stats.verify_ms / 1000.0)
                          << "s, verified: " << stats.verified_files
                          << ", mismatches: " << stats.hash_mismatches;
            }
            std::cout << "\n";
        }

        for (const auto& item : engine.items()) {
            if (item.failed()) {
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

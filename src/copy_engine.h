#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace copy_commando {

enum class CopyMode {
    Auto,
    Sync,
    Async
};

enum class ExistPolicy {
    Overwrite,
    Skip,
    Rename
};

struct CopyOptions {
    CopyMode mode{CopyMode::Auto};
    ExistPolicy on_exist{ExistPolicy::Overwrite};
    bool verify_crc32{false};
    size_t buffer_size_bytes{64 * 1024}; // 64 KB default
    size_t queue_depth{512};             // ~32 MB max in-flight at 64 KB chunks
    bool quiet{false};
};

struct CopyItem {
    std::filesystem::path source;
    std::filesystem::path dest;
    bool is_directory{false};
    uint64_t size{0};
    uint32_t source_crc32{0};
    uint32_t dest_crc32{0};
    bool skipped{false};
    bool failed{false};
    std::string error;
};

struct CopyStats {
    uint64_t total_files{0};
    uint64_t total_dirs{0};
    uint64_t total_bytes{0};
    uint64_t copied_files{0};
    uint64_t skipped_files{0};
    uint64_t failed_files{0};
    uint64_t crc_mismatches{0};
    uint64_t bytes_read{0};
    uint64_t bytes_written{0};
    bool used_async{false};
    double prepare_ms{0.0};
    double copy_ms{0.0};
    double verify_ms{0.0};
};

using ProgressCallback = std::function<void(uint64_t bytes_written,
                                            uint64_t total_bytes,
                                            uint64_t files_done,
                                            uint64_t total_files,
                                            const std::string& current_file)>;

class CopyEngine {
public:
    explicit CopyEngine(CopyOptions options = {});

    // Scans source and prepares copy plan. Throws std::runtime_error on fatal setup errors.
    void prepare(const std::filesystem::path& source,
                 const std::filesystem::path& destination);

    // Executes the copy (and optional CRC32 verification). Returns summary stats.
    CopyStats execute(const ProgressCallback& progress_cb = nullptr);

    const std::vector<CopyItem>& items() const { return items_; }
    const CopyStats& stats() const { return stats_; }

private:
    std::filesystem::path resolve_collision(const std::filesystem::path& dst) const;
    uint32_t compute_file_crc32(const std::filesystem::path& path, bool& ok) const;

    CopyOptions options_;
    std::vector<CopyItem> items_;
    std::vector<std::pair<std::filesystem::path, std::filesystem::path>> dirs_for_metadata_;
    CopyStats stats_;
};

} // namespace copy_commando

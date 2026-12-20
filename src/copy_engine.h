#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace copy_commando {

enum class CopyMode {
    Auto,
    Sync,
    Async
};

enum class Operation {
    Copy,
    Move
};

enum class VerifyAlgorithm {
    None,
    CRC32,
    SHA256
};

enum class ExistPolicy {
    Overwrite,
    OverwriteIfNewer,
    Skip,
    Rename
};

enum class ItemStatus {
    Queued,
    Copying,
    Verifying,
    Done,
    Verified,
    Skipped,
    Failed,
    HashMismatch,
    Canceled
};

inline const char* item_status_label(ItemStatus st) {
    switch (st) {
        case ItemStatus::Queued: return "Queued";
        case ItemStatus::Copying: return "Copying";
        case ItemStatus::Verifying: return "Verifying";
        case ItemStatus::Done: return "Done";
        case ItemStatus::Verified: return "Verified";
        case ItemStatus::Skipped: return "Skipped";
        case ItemStatus::Failed: return "Failed";
        case ItemStatus::HashMismatch: return "Mismatch";
        case ItemStatus::Canceled: return "Canceled";
    }
    return "Unknown";
}

struct CopyOptions {
    Operation operation{Operation::Copy};
    CopyMode mode{CopyMode::Auto};
    ExistPolicy on_exist{ExistPolicy::Overwrite};
    VerifyAlgorithm verify{VerifyAlgorithm::None};
    size_t buffer_size_bytes{1024 * 1024}; // 1 MB default
    size_t queue_depth{64};                // ~64 MB max in-flight at 1 MB chunks
    bool quiet{false};
};

struct CopyItem {
    std::filesystem::path source;
    std::filesystem::path dest;
    bool is_directory{false};
    uint64_t size{0};
    uint64_t bytes_copied{0};
    std::string source_hash;
    std::string dest_hash;
    ItemStatus status{ItemStatus::Queued};
    std::string error;

    bool skipped() const { return status == ItemStatus::Skipped; }
    bool failed() const {
        return status == ItemStatus::Failed || status == ItemStatus::HashMismatch;
    }
};

struct CopyStats {
    uint64_t total_files{0};
    uint64_t total_dirs{0};
    uint64_t total_bytes{0};
    uint64_t copied_files{0};
    uint64_t verified_files{0};
    uint64_t skipped_files{0};
    uint64_t failed_files{0};
    uint64_t hash_mismatches{0};
    uint64_t bytes_read{0};
    uint64_t bytes_written{0};
    bool used_async{false};
    bool canceled{false};
    double prepare_ms{0.0};
    double copy_ms{0.0};
    double verify_ms{0.0};
};

struct ProgressSnapshot {
    uint64_t total_bytes{0};
    uint64_t bytes_written{0};
    uint64_t total_files{0};
    uint64_t files_done{0};
    uint64_t current_file_bytes{0};
    uint64_t current_file_size{0};
    std::string current_file;
    std::string phase; // "Preparing", "Copying", "Verifying", "Paused", "Done", "Canceled"
};

using ProgressCallback = std::function<void(const ProgressSnapshot&)>;

class CopyEngine {
public:
    explicit CopyEngine(CopyOptions options = {});

    // Prepare single source -> destination
    void prepare(const std::filesystem::path& source,
                 const std::filesystem::path& destination);

    // Prepare multiple sources -> destination directory
    void prepare_multi(const std::vector<std::filesystem::path>& sources,
                       const std::filesystem::path& destination);

    // Dynamically appends new sources to an already-running transfer using the same
    // destination and operation (Copy/Move). Returns number of files added.
    size_t enqueue_live(const std::vector<std::filesystem::path>& sources);

    // Executes the copy/move (and optional verification). Thread-safe with pause/resume/cancel.
    CopyStats execute(const ProgressCallback& progress_cb = nullptr);

    // Re-queues only failed/mismatch/canceled items and executes again.
    CopyStats retry_failed(const ProgressCallback& progress_cb = nullptr);

    // Live transfer controls (safe to call from UI thread)
    void pause();
    void resume();
    void cancel();
    bool is_paused() const { return paused_.load(); }
    bool is_canceled() const { return canceled_.load(); }

    // Thread-safe snapshot of items for UI rendering
    std::vector<CopyItem> items_snapshot() const;
    const std::vector<CopyItem>& items() const { return items_; }
    const CopyStats& stats() const { return stats_; }

    // Export transfer report to CSV or plain text
    bool export_report(const std::filesystem::path& report_path, bool csv = true) const;

private:
    void wait_if_paused();
    std::filesystem::path resolve_collision(const std::filesystem::path& dst) const;
    void scan_sources_into(const std::vector<std::filesystem::path>& sources,
                           const std::filesystem::path& destination,
                           bool force_into_dir,
                           std::vector<CopyItem>& out_items,
                           std::vector<std::pair<std::filesystem::path, std::filesystem::path>>& out_dirs,
                           uint64_t& out_files,
                           uint64_t& out_dirs_count,
                           uint64_t& out_bytes) const;
    std::string compute_file_hash(const std::filesystem::path& path,
                                  VerifyAlgorithm algo,
                                  bool& ok);
    CopyStats run_items(const std::vector<size_t>& initial_indices,
                        const ProgressCallback& progress_cb);

    CopyOptions options_;
    mutable std::mutex items_mutex_;
    std::vector<CopyItem> items_;
    std::vector<std::pair<std::filesystem::path, std::filesystem::path>> dirs_for_metadata_;
    std::vector<size_t> live_pending_indices_;
    std::filesystem::path active_destination_;
    CopyStats stats_;

    std::atomic<bool> paused_{false};
    std::atomic<bool> canceled_{false};
    std::mutex pause_mutex_;
    std::condition_variable pause_cv_;
    std::chrono::steady_clock::time_point pause_started_at_;
    double paused_accumulated_ms_{0.0};
};

} // namespace copy_commando

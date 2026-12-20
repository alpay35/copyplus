#include "copy_engine.h"

#include "concurrent_queue.h"
#include "crc32.h"
#include "platform.h"
#include "sha256.h"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <thread>

namespace copy_commando {

namespace fs = std::filesystem;

namespace {

FILE* open_file_read(const fs::path& p) {
#ifdef _WIN32
    auto lp = platform::make_long_path(p);
    FILE* fp = nullptr;
    if (_wfopen_s(&fp, lp.c_str(), L"rb") != 0) {
        return nullptr;
    }
    return fp;
#else
    return std::fopen(p.c_str(), "rb");
#endif
}

FILE* open_file_write(const fs::path& p) {
#ifdef _WIN32
    auto lp = platform::make_long_path(p);
    FILE* fp = nullptr;
    if (_wfopen_s(&fp, lp.c_str(), L"wb") != 0) {
        return nullptr;
    }
    return fp;
#else
    return std::fopen(p.c_str(), "wb");
#endif
}

std::string format_crc32(uint32_t crc) {
    std::ostringstream oss;
    oss << std::hex << std::uppercase << std::setfill('0') << std::setw(8) << crc;
    return oss.str();
}

std::string csv_escape(const std::string& s) {
    std::string out = "\"";
    for (char c : s) {
        if (c == '"') out += "\"\"";
        else out += c;
    }
    out += "\"";
    return out;
}

struct WriteTask {
    size_t item_index{0};
    std::vector<uint8_t> data;
    bool is_first{false};
    bool is_last{false};
    bool is_dir{false};
    bool abort_file{false};
};

void remove_partial_dest(const fs::path& dst) {
    if (dst.empty()) return;
    std::error_code ec;
    auto lp = platform::make_long_path(dst);
    if (fs::exists(lp, ec) && !fs::is_directory(lp, ec)) {
        fs::remove(lp, ec);
    }
}

} // namespace

CopyEngine::CopyEngine(CopyOptions options) : options_(std::move(options)) {
    if (options_.buffer_size_bytes < 4096) {
        options_.buffer_size_bytes = 4096;
    }
    if (options_.queue_depth < 4) {
        options_.queue_depth = 4;
    }
}

void CopyEngine::pause() {
    std::lock_guard<std::mutex> lock(pause_mutex_);
    if (!paused_.load()) {
        paused_.store(true);
        pause_started_at_ = std::chrono::steady_clock::now();
    }
}

void CopyEngine::resume() {
    {
        std::lock_guard<std::mutex> lock(pause_mutex_);
        if (paused_.load()) {
            auto now = std::chrono::steady_clock::now();
            paused_accumulated_ms_ +=
                std::chrono::duration<double, std::milli>(now - pause_started_at_).count();
            paused_.store(false);
        }
    }
    pause_cv_.notify_all();
}

void CopyEngine::cancel() {
    {
        std::lock_guard<std::mutex> lock(pause_mutex_);
        if (paused_.load()) {
            auto now = std::chrono::steady_clock::now();
            paused_accumulated_ms_ +=
                std::chrono::duration<double, std::milli>(now - pause_started_at_).count();
            paused_.store(false);
        }
        canceled_.store(true);
    }
    pause_cv_.notify_all();
}

void CopyEngine::wait_if_paused() {
    if (!paused_.load(std::memory_order_relaxed)) {
        return;
    }
    std::unique_lock<std::mutex> lock(pause_mutex_);
    pause_cv_.wait(lock, [this] {
        return !paused_.load() || canceled_.load();
    });
}

std::vector<CopyItem> CopyEngine::items_snapshot() const {
    std::lock_guard<std::mutex> lock(items_mutex_);
    return items_;
}

fs::path CopyEngine::resolve_collision(const fs::path& dst) const {
    std::error_code ec;
    if (!fs::exists(platform::make_long_path(dst), ec)) {
        return dst;
    }

    auto parent = dst.parent_path();
    auto stem = dst.stem().string();
    auto ext = dst.extension().string();

    uint64_t idx = 1;
    while (true) {
        fs::path candidate = parent / (stem + "_" + std::to_string(idx) + ext);
        if (!fs::exists(platform::make_long_path(candidate), ec)) {
            return candidate;
        }
        ++idx;
    }
}

void CopyEngine::prepare(const fs::path& source, const fs::path& destination) {
    prepare_multi({source}, destination);
}

void CopyEngine::scan_sources_into(
    const std::vector<fs::path>& sources,
    const fs::path& destination,
    bool force_into_dir,
    std::vector<CopyItem>& out_items,
    std::vector<std::pair<fs::path, fs::path>>& out_dirs,
    uint64_t& out_files,
    uint64_t& out_dirs_count,
    uint64_t& out_bytes) const {
    std::error_code ec;
    auto dst_long = platform::make_long_path(destination);
    bool dst_exists = fs::exists(dst_long, ec);
    bool dst_is_dir = dst_exists && fs::is_directory(dst_long, ec);
    bool multi_mode = force_into_dir || (sources.size() > 1);

    for (const auto& source : sources) {
        auto src_long = platform::make_long_path(source);
        if (!fs::exists(src_long, ec)) {
            throw std::runtime_error("Source path does not exist: " + source.string());
        }

        bool src_is_dir = fs::is_directory(src_long, ec);

        if (!src_is_dir) {
            fs::path target_file = (dst_is_dir || multi_mode)
                                       ? (destination / source.filename())
                                       : destination;
            CopyItem item;
            item.source = source;
            item.dest = target_file;
            item.is_directory = false;
            item.size = fs::file_size(src_long, ec);
            if (ec) {
                item.size = 0;
                ec.clear();
            }
            out_items.push_back(std::move(item));
            out_files++;
            out_bytes += out_items.back().size;
        } else {
            fs::path target_root = destination;
            if ((dst_is_dir || multi_mode) && source.has_filename() && !source.filename().empty()) {
                if (fs::weakly_canonical(source, ec) != fs::weakly_canonical(destination, ec)) {
                    target_root = destination / source.filename();
                }
            }

            CopyItem root_dir;
            root_dir.source = source;
            root_dir.dest = target_root;
            root_dir.is_directory = true;
            out_items.push_back(root_dir);
            out_dirs.emplace_back(source, target_root);
            out_dirs_count++;

            fs::recursive_directory_iterator it(
                src_long, fs::directory_options::skip_permission_denied, ec);
            fs::recursive_directory_iterator end;

            for (; it != end; it.increment(ec)) {
                if (ec) {
                    ec.clear();
                    continue;
                }
                const auto& entry = *it;
                fs::path rel = fs::relative(entry.path(), src_long, ec);
                if (ec) {
                    ec.clear();
                    continue;
                }

                fs::path src_item = source / rel;
                fs::path dst_item = target_root / rel;

                CopyItem item;
                item.source = src_item;
                item.dest = dst_item;
                item.is_directory = entry.is_directory(ec);
                if (item.is_directory) {
                    out_dirs_count++;
                    out_dirs.emplace_back(src_item, dst_item);
                } else if (entry.is_regular_file(ec)) {
                    item.size = entry.file_size(ec);
                    if (ec) {
                        item.size = 0;
                        ec.clear();
                    }
                    out_files++;
                    out_bytes += item.size;
                } else {
                    continue;
                }
                out_items.push_back(std::move(item));
            }
        }
    }
}

void CopyEngine::prepare_multi(const std::vector<fs::path>& sources,
                               const fs::path& destination) {
    auto t0 = std::chrono::steady_clock::now();

    canceled_.store(false);
    paused_.store(false);

    {
        std::lock_guard<std::mutex> lock(items_mutex_);
        items_.clear();
        dirs_for_metadata_.clear();
        live_pending_indices_.clear();
        active_destination_ = destination;
        stats_ = CopyStats{};
    }

    if (sources.empty()) {
        throw std::runtime_error("No source paths provided.");
    }

    std::error_code ec;
    auto first_src_long = platform::make_long_path(sources.front());
    if (!fs::exists(first_src_long, ec)) {
        throw std::runtime_error("Source path does not exist: " + sources.front().string());
    }

    if (options_.mode == CopyMode::Async) {
        stats_.used_async = true;
    } else if (options_.mode == CopyMode::Sync) {
        stats_.used_async = false;
    } else {
        auto same = platform::is_same_physical_device(sources.front(), destination);
        stats_.used_async = same.has_value() ? !(*same) : true;
    }

    std::vector<CopyItem> collected;
    std::vector<std::pair<fs::path, fs::path>> collected_dirs;
    uint64_t total_files = 0;
    uint64_t total_dirs = 0;
    uint64_t total_bytes = 0;

    scan_sources_into(sources, destination, false, collected, collected_dirs,
                      total_files, total_dirs, total_bytes);

    // Check available disk space on destination
    fs::path space_probe = destination;
    while (!space_probe.empty() && !fs::exists(platform::make_long_path(space_probe), ec)) {
        auto parent = space_probe.parent_path();
        if (parent == space_probe) break;
        space_probe = parent;
    }
    if (!space_probe.empty()) {
        auto si = fs::space(platform::make_long_path(space_probe), ec);
        if (!ec && si.available < total_bytes) {
            throw std::runtime_error(
                "Insufficient disk space on destination. Required: " +
                std::to_string(total_bytes) + " bytes, Available: " +
                std::to_string(si.available) + " bytes.");
        }
    }

    {
        std::lock_guard<std::mutex> lock(items_mutex_);
        items_ = std::move(collected);
        dirs_for_metadata_ = std::move(collected_dirs);
        stats_.total_files = total_files;
        stats_.total_dirs = total_dirs;
        stats_.total_bytes = total_bytes;
    }

    auto t1 = std::chrono::steady_clock::now();
    stats_.prepare_ms =
        std::chrono::duration<double, std::milli>(t1 - t0).count();
}

size_t CopyEngine::enqueue_live(const std::vector<fs::path>& sources) {
    if (sources.empty() || canceled_.load()) return 0;

    fs::path dest;
    {
        std::lock_guard<std::mutex> lock(items_mutex_);
        dest = active_destination_;
    }
    if (dest.empty()) return 0;

    std::vector<CopyItem> added_items;
    std::vector<std::pair<fs::path, fs::path>> added_dirs;
    uint64_t added_files = 0;
    uint64_t added_dirs_count = 0;
    uint64_t added_bytes = 0;

    try {
        scan_sources_into(sources, dest, true, added_items, added_dirs,
                          added_files, added_dirs_count, added_bytes);
    } catch (...) {
        return 0;
    }

    if (added_items.empty()) return 0;

    std::lock_guard<std::mutex> lock(items_mutex_);
    size_t start_idx = items_.size();
    for (auto& it : added_items) {
        items_.push_back(std::move(it));
        live_pending_indices_.push_back(start_idx++);
    }
    for (auto& d : added_dirs) {
        dirs_for_metadata_.push_back(std::move(d));
    }
    stats_.total_files += added_files;
    stats_.total_dirs += added_dirs_count;
    stats_.total_bytes += added_bytes;
    return static_cast<size_t>(added_files);
}

std::string CopyEngine::compute_file_hash(const fs::path& path,
                                          VerifyAlgorithm algo,
                                          bool& ok) {
    FILE* fp = open_file_read(path);
    if (!fp) {
        ok = false;
        return {};
    }
    std::vector<uint8_t> buf(options_.buffer_size_bytes);
    uint32_t crc = 0;
    Sha256 sha;

    while (true) {
        wait_if_paused();
        if (canceled_.load()) {
            std::fclose(fp);
            ok = false;
            return {};
        }

        size_t n = std::fread(buf.data(), 1, buf.size(), fp);
        if (n > 0) {
            if (algo == VerifyAlgorithm::CRC32) {
                crc = crc32::compute(buf.data(), n, crc);
            } else if (algo == VerifyAlgorithm::SHA256) {
                sha.update(buf.data(), n);
            }
        }
        if (n < buf.size()) {
            if (std::ferror(fp)) {
                std::fclose(fp);
                ok = false;
                return {};
            }
            break;
        }
    }
    std::fclose(fp);
    ok = true;
    return (algo == VerifyAlgorithm::CRC32) ? format_crc32(crc) : sha.final_hex();
}

CopyStats CopyEngine::execute(const ProgressCallback& progress_cb) {
    std::vector<size_t> all_indices;
    {
        std::lock_guard<std::mutex> lock(items_mutex_);
        all_indices.reserve(items_.size());
        for (size_t i = 0; i < items_.size(); ++i) {
            all_indices.push_back(i);
        }
    }
    return run_items(all_indices, progress_cb);
}

CopyStats CopyEngine::retry_failed(const ProgressCallback& progress_cb) {
    canceled_.store(false);
    paused_.store(false);

    std::vector<size_t> retry_indices;
    uint64_t retry_files = 0;
    uint64_t retry_bytes = 0;
    {
        std::lock_guard<std::mutex> lock(items_mutex_);
        for (size_t i = 0; i < items_.size(); ++i) {
            auto& item = items_[i];
            if (item.status == ItemStatus::Failed ||
                item.status == ItemStatus::HashMismatch ||
                item.status == ItemStatus::Canceled) {
                item.status = ItemStatus::Queued;
                item.bytes_copied = 0;
                item.error.clear();
                item.source_hash.clear();
                item.dest_hash.clear();
                retry_indices.push_back(i);
                if (!item.is_directory) {
                    retry_files++;
                    retry_bytes += item.size;
                }
            }
        }
        stats_.total_files = retry_files;
        stats_.total_bytes = retry_bytes;
        stats_.copied_files = 0;
        stats_.verified_files = 0;
        stats_.skipped_files = 0;
        stats_.failed_files = 0;
        stats_.hash_mismatches = 0;
        stats_.bytes_read = 0;
        stats_.bytes_written = 0;
        stats_.canceled = false;
    }
    return run_items(retry_indices, progress_cb);
}

CopyStats CopyEngine::run_items(const std::vector<size_t>& initial_indices,
                                const ProgressCallback& progress_cb) {
    {
        std::lock_guard<std::mutex> lock(pause_mutex_);
        paused_accumulated_ms_ = 0.0;
    }
    auto t0 = std::chrono::steady_clock::now();

    std::atomic<uint64_t> bytes_read{0};
    std::atomic<uint64_t> bytes_written{0};
    std::atomic<uint64_t> files_done{0};

    std::vector<size_t> all_processed_indices;

    auto resolve_policy_for_item = [&](size_t idx) {
        std::lock_guard<std::mutex> lock(items_mutex_);
        auto& item = items_[idx];
        if (item.is_directory || item.status != ItemStatus::Queued) return;
        std::error_code ec;
        auto dst_lp = platform::make_long_path(item.dest);
        if (fs::exists(dst_lp, ec)) {
            if (options_.on_exist == ExistPolicy::Skip) {
                item.status = ItemStatus::Skipped;
                stats_.skipped_files++;
                files_done.fetch_add(1, std::memory_order_relaxed);
            } else if (options_.on_exist == ExistPolicy::OverwriteIfNewer) {
                auto src_time = fs::last_write_time(platform::make_long_path(item.source), ec);
                auto dst_time = fs::last_write_time(dst_lp, ec);
                if (!ec && src_time <= dst_time) {
                    item.status = ItemStatus::Skipped;
                    item.error = "Destination is newer or same age";
                    stats_.skipped_files++;
                    files_done.fetch_add(1, std::memory_order_relaxed);
                }
            } else if (options_.on_exist == ExistPolicy::Rename) {
                item.dest = resolve_collision(item.dest);
            }
        }
    };

    auto emit_progress = [&](uint64_t cur_bytes, uint64_t cur_size,
                             const std::string& cur_name, const std::string& phase) {
        if (!progress_cb) return;
        ProgressSnapshot snap;
        {
            std::lock_guard<std::mutex> lock(items_mutex_);
            snap.total_bytes = stats_.total_bytes;
            snap.total_files = stats_.total_files;
        }
        snap.bytes_written = bytes_written.load(std::memory_order_relaxed);
        snap.files_done = files_done.load(std::memory_order_relaxed);
        snap.current_file_bytes = cur_bytes;
        snap.current_file_size = cur_size;
        snap.current_file = cur_name;
        snap.phase = paused_.load() ? "Paused" : phase;
        progress_cb(snap);
    };

    auto last_progress_emit = std::chrono::steady_clock::now();
    uint64_t current_file_written = 0;

    auto close_and_delete_partial = [&](FILE*& current_fp, size_t& current_idx,
                                        const char* reason, ItemStatus new_status) {
        if (current_fp) {
            std::fclose(current_fp);
            current_fp = nullptr;
        }
        if (current_idx != static_cast<size_t>(-1)) {
            fs::path partial_dst;
            {
                std::lock_guard<std::mutex> lock(items_mutex_);
                if (current_idx < items_.size()) {
                    auto& item = items_[current_idx];
                    partial_dst = item.dest;
                    if (item.status == ItemStatus::Copying || item.status == ItemStatus::Queued) {
                        item.status = new_status;
                        item.error = reason;
                        if (new_status == ItemStatus::Failed) {
                            stats_.failed_files++;
                        }
                    }
                }
            }
            remove_partial_dest(partial_dst);
            current_idx = static_cast<size_t>(-1);
        }
    };

    auto write_task_handler = [&](WriteTask& task, FILE*& current_fp, size_t& current_idx) {
        wait_if_paused();
        if (canceled_.load()) {
            close_and_delete_partial(current_fp, current_idx,
                                     "Canceled (partial file removed)", ItemStatus::Canceled);
            return;
        }

        if (task.abort_file) {
            if (current_idx == task.item_index) {
                close_and_delete_partial(current_fp, current_idx,
                                         "Read error (partial file removed)", ItemStatus::Failed);
            }
            return;
        }

        fs::path src_path;
        fs::path dst_path;
        uint64_t item_size = 0;
        {
            std::lock_guard<std::mutex> lock(items_mutex_);
            auto& item = items_[task.item_index];
            src_path = item.source;
            dst_path = item.dest;
            item_size = item.size;
        }

        if (task.is_dir) {
            std::error_code ec;
            fs::create_directories(platform::make_long_path(dst_path), ec);
            std::lock_guard<std::mutex> lock(items_mutex_);
            auto& item = items_[task.item_index];
            if (ec) {
                item.status = ItemStatus::Failed;
                item.error = "Failed to create directory: " + ec.message();
            } else {
                item.status = ItemStatus::Done;
            }
            return;
        }

        if (task.is_first) {
            if (current_fp) {
                std::fclose(current_fp);
                current_fp = nullptr;
            }
            current_file_written = 0;
            std::error_code ec;
            auto parent = dst_path.parent_path();
            if (!parent.empty()) {
                fs::create_directories(platform::make_long_path(parent), ec);
            }
            current_fp = open_file_write(dst_path);
            current_idx = task.item_index;
            if (!current_fp) {
                std::lock_guard<std::mutex> lock(items_mutex_);
                auto& item = items_[task.item_index];
                item.status = ItemStatus::Failed;
                item.error = "Failed to open destination file for writing";
                stats_.failed_files++;
                files_done.fetch_add(1, std::memory_order_relaxed);
                current_idx = static_cast<size_t>(-1);
                return;
            }
            platform::preallocate_file(current_fp, item_size);
            {
                std::lock_guard<std::mutex> lock(items_mutex_);
                items_[task.item_index].status = ItemStatus::Copying;
            }
            emit_progress(0, item_size, src_path.filename().string(), "Copying");
        }

        if (current_fp && current_idx == task.item_index) {
            if (!task.data.empty()) {
                size_t written = std::fwrite(task.data.data(), 1, task.data.size(), current_fp);
                if (written != task.data.size()) {
                    close_and_delete_partial(current_fp, current_idx,
                                             "Write error (partial file removed)", ItemStatus::Failed);
                    files_done.fetch_add(1, std::memory_order_relaxed);
                    return;
                }
                bytes_written.fetch_add(written, std::memory_order_relaxed);
                current_file_written += written;
            }

            if (task.is_last) {
                std::fclose(current_fp);
                current_fp = nullptr;
                current_idx = static_cast<size_t>(-1);
                platform::preserve_metadata(src_path, dst_path);
                {
                    std::lock_guard<std::mutex> lock(items_mutex_);
                    items_[task.item_index].bytes_copied = current_file_written;
                    items_[task.item_index].status = ItemStatus::Done;
                    stats_.copied_files++;
                }
                files_done.fetch_add(1, std::memory_order_relaxed);
                emit_progress(item_size, item_size, src_path.filename().string(), "Copying");
            } else {
                auto now_emit = std::chrono::steady_clock::now();
                if (std::chrono::duration<double, std::milli>(now_emit - last_progress_emit).count() >= 60.0) {
                    last_progress_emit = now_emit;
                    {
                        std::lock_guard<std::mutex> lock(items_mutex_);
                        items_[task.item_index].bytes_copied = current_file_written;
                    }
                    emit_progress(current_file_written, item_size, src_path.filename().string(), "Copying");
                }
            }
        }
    };

    std::vector<size_t> wave_indices = initial_indices;
    double total_verify_ms = 0.0;

    while (!wave_indices.empty() && !canceled_.load()) {
        std::vector<size_t> active_wave;

        auto read_and_enqueue = [&](auto&& push_fn) {
            std::vector<size_t> queue_indices = wave_indices;
            for (size_t pos = 0; pos < queue_indices.size(); ++pos) {
                // Pull any live drag-and-drop items that arrived mid-transfer!
                {
                    std::lock_guard<std::mutex> lock(items_mutex_);
                    if (!live_pending_indices_.empty()) {
                        queue_indices.insert(queue_indices.end(),
                                             live_pending_indices_.begin(),
                                             live_pending_indices_.end());
                        live_pending_indices_.clear();
                    }
                }

                size_t idx = queue_indices[pos];
                active_wave.push_back(idx);
                all_processed_indices.push_back(idx);

                wait_if_paused();
                if (canceled_.load()) {
                    std::lock_guard<std::mutex> lock(items_mutex_);
                    if (items_[idx].status == ItemStatus::Queued ||
                        items_[idx].status == ItemStatus::Copying) {
                        items_[idx].status = ItemStatus::Canceled;
                    }
                    continue;
                }

                resolve_policy_for_item(idx);

                bool is_dir = false;
                bool is_skipped = false;
                fs::path src_path;
                {
                    std::lock_guard<std::mutex> lock(items_mutex_);
                    is_dir = items_[idx].is_directory;
                    is_skipped = items_[idx].skipped();
                    src_path = items_[idx].source;
                }
                if (is_skipped) continue;

                if (is_dir) {
                    WriteTask task;
                    task.item_index = idx;
                    task.is_dir = true;
                    push_fn(std::move(task));
                    continue;
                }

                FILE* src_fp = open_file_read(src_path);
                if (!src_fp) {
                    std::lock_guard<std::mutex> lock(items_mutex_);
                    items_[idx].status = ItemStatus::Failed;
                    items_[idx].error = "Failed to open source file for reading";
                    stats_.failed_files++;
                    files_done.fetch_add(1, std::memory_order_relaxed);
                    continue;
                }

                uint32_t crc = 0;
                Sha256 sha;
                bool first = true;
                while (true) {
                    wait_if_paused();
                    if (canceled_.load()) {
                        std::lock_guard<std::mutex> lock(items_mutex_);
                        items_[idx].status = ItemStatus::Canceled;
                        break;
                    }

                    std::vector<uint8_t> buf(options_.buffer_size_bytes);
                    size_t n = std::fread(buf.data(), 1, buf.size(), src_fp);
                    bool eof = (n < buf.size());
                    bool read_err = eof && std::ferror(src_fp);

                    if (read_err) {
                        std::lock_guard<std::mutex> lock(items_mutex_);
                        items_[idx].status = ItemStatus::Failed;
                        items_[idx].error = "Read error (partial file removed)";
                        stats_.failed_files++;
                        files_done.fetch_add(1, std::memory_order_relaxed);
                        WriteTask abort_task;
                        abort_task.item_index = idx;
                        abort_task.abort_file = true;
                        push_fn(std::move(abort_task));
                        break;
                    }

                    buf.resize(n);
                    if (n > 0) {
                        bytes_read.fetch_add(n, std::memory_order_relaxed);
                        if (options_.verify == VerifyAlgorithm::CRC32) {
                            crc = crc32::compute(buf.data(), n, crc);
                        } else if (options_.verify == VerifyAlgorithm::SHA256) {
                            sha.update(buf.data(), n);
                        }
                    }

                    WriteTask task;
                    task.item_index = idx;
                    task.data = std::move(buf);
                    task.is_first = first;
                    task.is_last = eof;
                    first = false;
                    if (!push_fn(std::move(task))) {
                        break;
                    }

                    if (eof) {
                        if (options_.verify == VerifyAlgorithm::CRC32) {
                            std::lock_guard<std::mutex> lock(items_mutex_);
                            items_[idx].source_hash = format_crc32(crc);
                        } else if (options_.verify == VerifyAlgorithm::SHA256) {
                            std::lock_guard<std::mutex> lock(items_mutex_);
                            items_[idx].source_hash = sha.final_hex();
                        }
                        break;
                    }
                }
                std::fclose(src_fp);
            }
        };

        if (stats_.used_async) {
            BoundedQueue<WriteTask> queue(options_.queue_depth);

            std::thread writer([&]() {
                FILE* current_fp = nullptr;
                size_t current_idx = static_cast<size_t>(-1);
                WriteTask task;
                while (queue.pop(task)) {
                    write_task_handler(task, current_fp, current_idx);
                }
                // If canceled or aborted mid-file, ensure partial destination file is deleted!
                if (current_fp) {
                    close_and_delete_partial(current_fp, current_idx,
                                             "Canceled (partial file removed)", ItemStatus::Canceled);
                }
            });

            read_and_enqueue([&](WriteTask task) {
                if (canceled_.load() && !task.abort_file) return false;
                return queue.push(std::move(task));
            });

            queue.close();
            writer.join();
        } else {
            FILE* current_fp = nullptr;
            size_t current_idx = static_cast<size_t>(-1);
            std::vector<WriteTask> batch;
            batch.reserve(options_.queue_depth);

            auto flush_batch = [&]() {
                for (auto& task : batch) {
                    write_task_handler(task, current_fp, current_idx);
                }
                batch.clear();
            };

            read_and_enqueue([&](WriteTask task) {
                if (canceled_.load() && !task.abort_file) return false;
                batch.push_back(std::move(task));
                if (batch.size() >= options_.queue_depth || task.abort_file) {
                    flush_batch();
                }
                return true;
            });

            flush_batch();
            if (current_fp) {
                close_and_delete_partial(current_fp, current_idx,
                                         "Canceled (partial file removed)", ItemStatus::Canceled);
            }
        }

        // Optional hash read-back verification (CRC32 or SHA-256) for this wave
        if (options_.verify != VerifyAlgorithm::None && !canceled_.load()) {
            auto tv0 = std::chrono::steady_clock::now();
            for (size_t idx : active_wave) {
                wait_if_paused();
                if (canceled_.load()) break;

                fs::path dst_path;
                std::string expected_hash;
                uint64_t fsize = 0;
                {
                    std::lock_guard<std::mutex> lock(items_mutex_);
                    auto& item = items_[idx];
                    if (item.is_directory || item.status != ItemStatus::Done) continue;
                    item.status = ItemStatus::Verifying;
                    dst_path = item.dest;
                    expected_hash = item.source_hash;
                    fsize = item.size;
                }
                emit_progress(fsize, fsize, dst_path.filename().string(), "Verifying");

                bool ok = false;
                std::string actual_hash = compute_file_hash(dst_path, options_.verify, ok);

                bool remove_bad_dest = false;
                {
                    std::lock_guard<std::mutex> lock(items_mutex_);
                    auto& item = items_[idx];
                    if (canceled_.load()) {
                        item.status = ItemStatus::Canceled;
                        item.error = "Canceled during verification (destination file removed)";
                        remove_bad_dest = true;
                    } else {
                        item.dest_hash = actual_hash;
                        if (!ok || actual_hash != expected_hash) {
                            item.status = ItemStatus::HashMismatch;
                            item.error = ok ? "Hash mismatch (corrupted file removed)"
                                            : "Verification read error (file removed)";
                            stats_.hash_mismatches++;
                            stats_.failed_files++;
                            remove_bad_dest = true;
                        } else {
                            item.status = ItemStatus::Verified;
                            stats_.verified_files++;
                        }
                    }
                }
                if (remove_bad_dest) {
                    remove_partial_dest(dst_path);
                }
                if (canceled_.load()) break;
            }
            auto tv1 = std::chrono::steady_clock::now();
            total_verify_ms += std::chrono::duration<double, std::milli>(tv1 - tv0).count();
        }

        // Move mode: delete successfully copied (and verified, if enabled) sources for this wave
        if (options_.operation == Operation::Move && !canceled_.load()) {
            std::error_code ec;
            for (size_t idx : active_wave) {
                fs::path src_path;
                bool can_remove = false;
                {
                    std::lock_guard<std::mutex> lock(items_mutex_);
                    const auto& item = items_[idx];
                    if (!item.is_directory) {
                        bool ok_state = (options_.verify == VerifyAlgorithm::None)
                                            ? (item.status == ItemStatus::Done)
                                            : (item.status == ItemStatus::Verified);
                        if (ok_state) {
                            can_remove = true;
                            src_path = item.source;
                        }
                    }
                }
                if (can_remove) {
                    fs::remove(platform::make_long_path(src_path), ec);
                }
            }
        }

        // Check if any more live drag-and-drop items arrived during verify/move!
        wave_indices.clear();
        if (!canceled_.load()) {
            std::lock_guard<std::mutex> lock(items_mutex_);
            if (!live_pending_indices_.empty()) {
                wave_indices.swap(live_pending_indices_);
            }
        }
    }

    // Restore directory timestamps & remove now-empty source directories in Move mode
    if (!canceled_.load()) {
        std::vector<std::pair<fs::path, fs::path>> dirs_copy;
        {
            std::lock_guard<std::mutex> lock(items_mutex_);
            dirs_copy = dirs_for_metadata_;
        }
        for (auto it = dirs_copy.rbegin(); it != dirs_copy.rend(); ++it) {
            platform::preserve_metadata(it->first, it->second);
        }
        if (options_.operation == Operation::Move) {
            std::error_code ec;
            for (auto it = dirs_copy.rbegin(); it != dirs_copy.rend(); ++it) {
                auto lp = platform::make_long_path(it->first);
                if (fs::exists(lp, ec) && fs::is_empty(lp, ec)) {
                    fs::remove(lp, ec);
                }
            }
        }
    }

    auto t1 = std::chrono::steady_clock::now();
    double raw_copy_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    double paused_ms = 0.0;
    {
        std::lock_guard<std::mutex> lock(pause_mutex_);
        paused_ms = paused_accumulated_ms_;
    }
    stats_.verify_ms = total_verify_ms;
    stats_.copy_ms = std::max(0.0, raw_copy_ms - paused_ms - total_verify_ms);
    stats_.bytes_read = bytes_read.load();
    stats_.bytes_written = bytes_written.load();

    stats_.canceled = canceled_.load();
    emit_progress(0, 0, "", stats_.canceled ? "Canceled" : "Done");
    return stats_;
}

bool CopyEngine::export_report(const fs::path& report_path, bool csv) const {
    std::ofstream out(report_path);
    if (!out.is_open()) {
        return false;
    }

    auto snap = items_snapshot();
    if (csv) {
        out << "Index,Type,Status,Size,Source,Destination,SourceHash,DestHash,Error\n";
        for (size_t i = 0; i < snap.size(); ++i) {
            const auto& item = snap[i];
            out << (i + 1) << ","
                << (item.is_directory ? "DIR" : "FILE") << ","
                << item_status_label(item.status) << ","
                << item.size << ","
                << csv_escape(item.source.string()) << ","
                << csv_escape(item.dest.string()) << ","
                << csv_escape(item.source_hash) << ","
                << csv_escape(item.dest_hash) << ","
                << csv_escape(item.error) << "\n";
        }
    } else {
        out << "CopyPlus Transfer Report\n"
            << "========================\n"
            << "Total files:   " << stats_.total_files << "\n"
            << "Copied:        " << stats_.copied_files << "\n"
            << "Verified:      " << stats_.verified_files << "\n"
            << "Skipped:       " << stats_.skipped_files << "\n"
            << "Failed:        " << stats_.failed_files << "\n"
            << "Hash mismatch: " << stats_.hash_mismatches << "\n\n";
        for (size_t i = 0; i < snap.size(); ++i) {
            const auto& item = snap[i];
            out << "[" << item_status_label(item.status) << "] "
                << item.source.string() << " -> " << item.dest.string();
            if (!item.source_hash.empty()) {
                out << " | hash=" << item.source_hash;
            }
            if (!item.error.empty()) {
                out << " | err=" << item.error;
            }
            out << "\n";
        }
    }
    return true;
}

} // namespace copy_commando

#include "copy_engine.h"

#include "concurrent_queue.h"
#include "crc32.h"
#include "platform.h"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <future>
#include <memory>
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

struct WriteTask {
    size_t item_index{0};
    std::vector<uint8_t> data;
    bool is_first{false};
    bool is_last{false};
    bool is_dir{false};
};

} // namespace

CopyEngine::CopyEngine(CopyOptions options) : options_(std::move(options)) {
    if (options_.buffer_size_bytes < 4096) {
        options_.buffer_size_bytes = 4096;
    }
    if (options_.queue_depth < 4) {
        options_.queue_depth = 4;
    }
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
    auto t0 = std::chrono::steady_clock::now();

    items_.clear();
    dirs_for_metadata_.clear();
    stats_ = CopyStats{};

    std::error_code ec;
    auto src_long = platform::make_long_path(source);
    if (!fs::exists(src_long, ec)) {
        throw std::runtime_error("Source path does not exist: " + source.string());
    }

    // Decide sync vs async
    if (options_.mode == CopyMode::Async) {
        stats_.used_async = true;
    } else if (options_.mode == CopyMode::Sync) {
        stats_.used_async = false;
    } else {
        auto same = platform::is_same_physical_device(source, destination);
        // Same physical disk -> sync to avoid head/IO contention; distinct disks -> async
        stats_.used_async = same.has_value() ? !(*same) : true;
    }

    bool src_is_dir = fs::is_directory(src_long, ec);
    auto dst_long = platform::make_long_path(destination);
    bool dst_exists = fs::exists(dst_long, ec);
    bool dst_is_dir = dst_exists && fs::is_directory(dst_long, ec);

    if (!src_is_dir) {
        fs::path target_file = dst_is_dir ? (destination / source.filename()) : destination;
        CopyItem item;
        item.source = source;
        item.dest = target_file;
        item.is_directory = false;
        item.size = fs::file_size(src_long, ec);
        if (ec) {
            item.size = 0;
        }
        items_.push_back(std::move(item));
        stats_.total_files = 1;
        stats_.total_bytes = items_.back().size;
    } else {
        fs::path target_root = destination;
        if (dst_is_dir && source.has_filename() && !source.filename().empty()) {
            // If copying folder into existing folder, preserve folder name unless identical
            if (fs::weakly_canonical(source, ec) != fs::weakly_canonical(destination, ec)) {
                target_root = destination / source.filename();
            }
        }

        CopyItem root_dir;
        root_dir.source = source;
        root_dir.dest = target_root;
        root_dir.is_directory = true;
        items_.push_back(root_dir);
        dirs_for_metadata_.emplace_back(source, target_root);
        stats_.total_dirs = 1;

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
                stats_.total_dirs++;
                dirs_for_metadata_.emplace_back(src_item, dst_item);
            } else if (entry.is_regular_file(ec)) {
                item.size = entry.file_size(ec);
                if (ec) {
                    item.size = 0;
                    ec.clear();
                }
                stats_.total_files++;
                stats_.total_bytes += item.size;
            } else {
                // Skip special files (sockets, FIFOs, etc.)
                continue;
            }
            items_.push_back(std::move(item));
        }
    }

    // Check available disk space on destination
    fs::path space_probe = destination;
    while (!space_probe.empty() && !fs::exists(platform::make_long_path(space_probe), ec)) {
        auto parent = space_probe.parent_path();
        if (parent == space_probe) break;
        space_probe = parent;
    }
    if (!space_probe.empty()) {
        auto si = fs::space(platform::make_long_path(space_probe), ec);
        if (!ec && si.available < stats_.total_bytes) {
            throw std::runtime_error(
                "Insufficient disk space on destination. Required: " +
                std::to_string(stats_.total_bytes) + " bytes, Available: " +
                std::to_string(si.available) + " bytes.");
        }
    }

    auto t1 = std::chrono::steady_clock::now();
    stats_.prepare_ms =
        std::chrono::duration<double, std::milli>(t1 - t0).count();
}

uint32_t CopyEngine::compute_file_crc32(const fs::path& path, bool& ok) const {
    FILE* fp = open_file_read(path);
    if (!fp) {
        ok = false;
        return 0;
    }
    std::vector<uint8_t> buf(options_.buffer_size_bytes);
    uint32_t crc = 0;
    while (true) {
        size_t n = std::fread(buf.data(), 1, buf.size(), fp);
        if (n > 0) {
            crc = crc32::compute(buf.data(), n, crc);
        }
        if (n < buf.size()) {
            if (std::ferror(fp)) {
                std::fclose(fp);
                ok = false;
                return 0;
            }
            break;
        }
    }
    std::fclose(fp);
    ok = true;
    return crc;
}

CopyStats CopyEngine::execute(const ProgressCallback& progress_cb) {
    auto t0 = std::chrono::steady_clock::now();

    std::atomic<uint64_t> bytes_read{0};
    std::atomic<uint64_t> bytes_written{0};
    std::atomic<uint64_t> files_done{0};

    // Resolve existing-file policies upfront
    for (auto& item : items_) {
        if (item.is_directory) continue;
        std::error_code ec;
        if (fs::exists(platform::make_long_path(item.dest), ec)) {
            if (options_.on_exist == ExistPolicy::Skip) {
                item.skipped = true;
                stats_.skipped_files++;
            } else if (options_.on_exist == ExistPolicy::Rename) {
                item.dest = resolve_collision(item.dest);
            }
        }
    }

    auto write_task_handler = [&](WriteTask& task, FILE*& current_fp, size_t& current_idx) {
        auto& item = items_[task.item_index];
        if (task.is_dir) {
            std::error_code ec;
            fs::create_directories(platform::make_long_path(item.dest), ec);
            if (ec) {
                item.failed = true;
                item.error = "Failed to create directory: " + ec.message();
            }
            return;
        }

        if (task.is_first) {
            if (current_fp) {
                std::fclose(current_fp);
                current_fp = nullptr;
            }
            std::error_code ec;
            auto parent = item.dest.parent_path();
            if (!parent.empty()) {
                fs::create_directories(platform::make_long_path(parent), ec);
            }
            current_fp = open_file_write(item.dest);
            current_idx = task.item_index;
            if (!current_fp) {
                item.failed = true;
                item.error = "Failed to open destination file for writing";
                stats_.failed_files++;
                files_done.fetch_add(1, std::memory_order_relaxed);
                return;
            }
            platform::preallocate_file(current_fp, item.size);
        }

        if (current_fp && current_idx == task.item_index && !item.failed) {
            if (!task.data.empty()) {
                size_t written = std::fwrite(task.data.data(), 1, task.data.size(), current_fp);
                if (written != task.data.size()) {
                    item.failed = true;
                    item.error = "Write error";
                    std::fclose(current_fp);
                    current_fp = nullptr;
                    stats_.failed_files++;
                    files_done.fetch_add(1, std::memory_order_relaxed);
                    return;
                }
                bytes_written.fetch_add(written, std::memory_order_relaxed);
            }

            if (task.is_last) {
                std::fclose(current_fp);
                current_fp = nullptr;
                platform::preserve_metadata(item.source, item.dest);
                stats_.copied_files++;
                auto done = files_done.fetch_add(1, std::memory_order_relaxed) + 1;
                if (progress_cb) {
                    progress_cb(bytes_written.load(std::memory_order_relaxed),
                                stats_.total_bytes, done, stats_.total_files,
                                item.source.filename().string());
                }
            }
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
            if (current_fp) {
                std::fclose(current_fp);
            }
        });

        for (size_t i = 0; i < items_.size(); ++i) {
            auto& item = items_[i];
            if (item.skipped) continue;

            if (item.is_directory) {
                WriteTask task;
                task.item_index = i;
                task.is_dir = true;
                queue.push(std::move(task));
                continue;
            }

            FILE* src_fp = open_file_read(item.source);
            if (!src_fp) {
                item.failed = true;
                item.error = "Failed to open source file for reading";
                stats_.failed_files++;
                files_done.fetch_add(1, std::memory_order_relaxed);
                continue;
            }

            uint32_t crc = 0;
            bool first = true;
            while (true) {
                std::vector<uint8_t> buf(options_.buffer_size_bytes);
                size_t n = std::fread(buf.data(), 1, buf.size(), src_fp);
                bool eof = (n < buf.size());
                bool read_err = eof && std::ferror(src_fp);

                if (read_err) {
                    item.failed = true;
                    item.error = "Read error";
                    stats_.failed_files++;
                    files_done.fetch_add(1, std::memory_order_relaxed);
                    break;
                }

                buf.resize(n);
                if (n > 0) {
                    bytes_read.fetch_add(n, std::memory_order_relaxed);
                    if (options_.verify_crc32) {
                        crc = crc32::compute(buf.data(), n, crc);
                    }
                }

                WriteTask task;
                task.item_index = i;
                task.data = std::move(buf);
                task.is_first = first;
                task.is_last = eof;
                first = false;
                queue.push(std::move(task));

                if (eof) {
                    item.source_crc32 = crc;
                    break;
                }
            }
            std::fclose(src_fp);
        }

        queue.close();
        writer.join();
    } else {
        // Synchronous mode: buffered batching to avoid read/write thrashing on same disk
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

        for (size_t i = 0; i < items_.size(); ++i) {
            auto& item = items_[i];
            if (item.skipped) continue;

            if (item.is_directory) {
                WriteTask task;
                task.item_index = i;
                task.is_dir = true;
                batch.push_back(std::move(task));
                if (batch.size() >= options_.queue_depth) {
                    flush_batch();
                }
                continue;
            }

            FILE* src_fp = open_file_read(item.source);
            if (!src_fp) {
                item.failed = true;
                item.error = "Failed to open source file for reading";
                stats_.failed_files++;
                files_done.fetch_add(1, std::memory_order_relaxed);
                continue;
            }

            uint32_t crc = 0;
            bool first = true;
            while (true) {
                std::vector<uint8_t> buf(options_.buffer_size_bytes);
                size_t n = std::fread(buf.data(), 1, buf.size(), src_fp);
                bool eof = (n < buf.size());
                bool read_err = eof && std::ferror(src_fp);

                if (read_err) {
                    item.failed = true;
                    item.error = "Read error";
                    stats_.failed_files++;
                    files_done.fetch_add(1, std::memory_order_relaxed);
                    break;
                }

                buf.resize(n);
                if (n > 0) {
                    bytes_read.fetch_add(n, std::memory_order_relaxed);
                    if (options_.verify_crc32) {
                        crc = crc32::compute(buf.data(), n, crc);
                    }
                }

                WriteTask task;
                task.item_index = i;
                task.data = std::move(buf);
                task.is_first = first;
                task.is_last = eof;
                first = false;
                batch.push_back(std::move(task));

                if (batch.size() >= options_.queue_depth) {
                    flush_batch();
                }

                if (eof) {
                    item.source_crc32 = crc;
                    break;
                }
            }
            std::fclose(src_fp);
        }

        flush_batch();
        if (current_fp) {
            std::fclose(current_fp);
        }
    }

    // Restore directory timestamps in reverse order (deepest first)
    for (auto it = dirs_for_metadata_.rbegin(); it != dirs_for_metadata_.rend(); ++it) {
        platform::preserve_metadata(it->first, it->second);
    }

    auto t1 = std::chrono::steady_clock::now();
    stats_.copy_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    stats_.bytes_read = bytes_read.load();
    stats_.bytes_written = bytes_written.load();

    // Optional CRC32 read-back verification
    if (options_.verify_crc32) {
        auto tv0 = std::chrono::steady_clock::now();
        for (auto& item : items_) {
            if (item.is_directory || item.skipped || item.failed) continue;
            bool ok = false;
            item.dest_crc32 = compute_file_crc32(item.dest, ok);
            if (!ok || item.dest_crc32 != item.source_crc32) {
                item.failed = true;
                item.error = ok ? "CRC32 mismatch" : "Failed to read destination for CRC32 verification";
                stats_.crc_mismatches++;
                stats_.failed_files++;
            }
        }
        auto tv1 = std::chrono::steady_clock::now();
        stats_.verify_ms =
            std::chrono::duration<double, std::milli>(tv1 - tv0).count();
    }

    return stats_;
}

} // namespace copy_commando

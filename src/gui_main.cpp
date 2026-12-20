#include "copy_engine.h"
#include "shell_integration.h"

#include "imgui.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_opengl3.h"

#include <GLFW/glfw3.h>
#include <nfd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <iomanip>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

constexpr const char* kAppTitle = "CopyPlus 2.3.1";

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

std::string format_duration(double seconds) {
    if (seconds < 0.0 || !std::isfinite(seconds)) return "--:--";
    int total = static_cast<int>(seconds);
    int h = total / 3600;
    int m = (total % 3600) / 60;
    int s = total % 60;
    std::ostringstream oss;
    oss << std::setfill('0');
    if (h > 0) {
        oss << h << ":" << std::setw(2) << m << ":" << std::setw(2) << s;
    } else {
        oss << std::setw(2) << m << ":" << std::setw(2) << s;
    }
    return oss.str();
}

std::string to_lower_copy(const std::string& s) {
    std::string out = s;
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

struct FontSet {
    ImFont* regular{nullptr};
    ImFont* bold{nullptr};
    ImFont* title{nullptr};
};

FontSet load_modern_fonts(ImGuiIO& io, float dpi_scale) {
    FontSet fonts;
    if (dpi_scale < 1.0f) dpi_scale = 1.0f;

    // Glyph ranges: Basic Latin + Latin-1 Supplement + Latin Extended-A/B (Turkish ğĞüÜşŞıİöÖçÇ, European, symbols)
    static const ImWchar kGlyphRanges[] = {
        0x0020, 0x00FF, // Basic Latin + Latin-1 Supplement
        0x0100, 0x024F, // Latin Extended-A & B (Turkish, Central/Eastern European)
        0x2000, 0x206F, // General Punctuation (em-dash, bullet, ellipsis)
        0x2190, 0x21FF, // Arrows
        0,
    };

    const std::vector<std::string> regular_candidates = {
#ifdef __APPLE__
        "/System/Library/Fonts/SFNS.ttf",
        "/System/Library/Fonts/SFNSRounded.ttf",
        "/System/Library/Fonts/HelveticaNeue.ttc",
        "/System/Library/Fonts/Supplemental/Arial.ttf",
#elif defined(_WIN32)
        "C:\\Windows\\Fonts\\segoeui.ttf",
        "C:\\Windows\\Fonts\\arial.ttf",
        "C:\\Windows\\Fonts\\calibri.ttf",
#else
        "/usr/share/fonts/truetype/inter/Inter-Regular.ttf",
        "/usr/share/fonts/opentype/inter/Inter-Regular.otf",
        "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
#endif
    };

    const std::vector<std::string> bold_candidates = {
#ifdef __APPLE__
        "/System/Library/Fonts/SFNS.ttf",
        "/System/Library/Fonts/Supplemental/Arial Bold.ttf",
#elif defined(_WIN32)
        "C:\\Windows\\Fonts\\segoeuib.ttf",
        "C:\\Windows\\Fonts\\arialbd.ttf",
#else
        "/usr/share/fonts/truetype/inter/Inter-Bold.ttf",
        "/usr/share/fonts/truetype/noto/NotoSans-Bold.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSans-Bold.ttf",
        "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf",
#endif
    };

    auto find_first = [](const std::vector<std::string>& list) -> std::string {
        std::error_code ec;
        for (const auto& p : list) {
            if (std::filesystem::exists(p, ec)) return p;
        }
        return {};
    };

    std::string reg_path = find_first(regular_candidates);
    std::string bold_path = find_first(bold_candidates);
    if (bold_path.empty()) bold_path = reg_path;

    ImFontConfig cfg;
    cfg.OversampleH = 2;
    cfg.OversampleV = 2;
    cfg.PixelSnapH = true;

    if (!reg_path.empty()) {
        fonts.regular = io.Fonts->AddFontFromFileTTF(reg_path.c_str(), 15.5f * dpi_scale, &cfg, kGlyphRanges);
        fonts.bold = io.Fonts->AddFontFromFileTTF(bold_path.c_str(), 15.5f * dpi_scale, &cfg, kGlyphRanges);
        fonts.title = io.Fonts->AddFontFromFileTTF(bold_path.c_str(), 21.0f * dpi_scale, &cfg, kGlyphRanges);
        io.FontGlobalScale = 1.0f / dpi_scale;
    } else {
        io.Fonts->AddFontDefault();
        io.FontGlobalScale = 1.05f;
    }

    return fonts;
}

void apply_modern_theme(bool dark) {
    ImGuiStyle& style = ImGui::GetStyle();
    if (dark) {
        ImGui::StyleColorsDark();
    } else {
        ImGui::StyleColorsLight();
    }

    // Modern 2026 geometry & spacing
    style.WindowRounding = 10.0f;
    style.FrameRounding = 8.0f;
    style.ChildRounding = 10.0f;
    style.PopupRounding = 8.0f;
    style.ScrollbarRounding = 8.0f;
    style.GrabRounding = 8.0f;
    style.TabRounding = 8.0f;
    style.WindowBorderSize = 0.0f;
    style.ChildBorderSize = 1.0f;
    style.FrameBorderSize = 1.0f;
    style.PopupBorderSize = 1.0f;
    style.WindowPadding = ImVec2(18.0f, 16.0f);
    style.FramePadding = ImVec2(11.0f, 7.0f);
    style.CellPadding = ImVec2(10.0f, 6.0f);
    style.ItemSpacing = ImVec2(10.0f, 8.0f);
    style.ScrollbarSize = 11.0f;

    ImVec4* c = style.Colors;
    if (dark) {
        // Obsidian + Indigo/Emerald modern dark palette
        c[ImGuiCol_Text] = ImVec4(0.91f, 0.93f, 0.96f, 1.00f);
        c[ImGuiCol_TextDisabled] = ImVec4(0.54f, 0.59f, 0.66f, 1.00f);
        c[ImGuiCol_WindowBg] = ImVec4(0.055f, 0.067f, 0.090f, 1.00f);       // #0E1117
        c[ImGuiCol_ChildBg] = ImVec4(0.086f, 0.106f, 0.137f, 1.00f);        // #161B23
        c[ImGuiCol_PopupBg] = ImVec4(0.102f, 0.122f, 0.161f, 0.98f);        // #1A1F29
        c[ImGuiCol_Border] = ImVec4(0.188f, 0.216f, 0.263f, 0.90f);         // #303743
        c[ImGuiCol_BorderShadow] = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
        c[ImGuiCol_FrameBg] = ImVec4(0.118f, 0.141f, 0.184f, 1.00f);        // #1E242F
        c[ImGuiCol_FrameBgHovered] = ImVec4(0.157f, 0.188f, 0.243f, 1.00f);
        c[ImGuiCol_FrameBgActive] = ImVec4(0.184f, 0.224f, 0.294f, 1.00f);
        c[ImGuiCol_Button] = ImVec4(0.141f, 0.169f, 0.220f, 1.00f);
        c[ImGuiCol_ButtonHovered] = ImVec4(0.196f, 0.235f, 0.306f, 1.00f);
        c[ImGuiCol_ButtonActive] = ImVec4(0.125f, 0.153f, 0.200f, 1.00f);
        c[ImGuiCol_Header] = ImVec4(0.157f, 0.204f, 0.290f, 1.00f);
        c[ImGuiCol_HeaderHovered] = ImVec4(0.208f, 0.282f, 0.412f, 1.00f);
        c[ImGuiCol_HeaderActive] = ImVec4(0.231f, 0.510f, 0.965f, 0.85f);
        c[ImGuiCol_Separator] = ImVec4(0.188f, 0.216f, 0.263f, 0.80f);
        c[ImGuiCol_CheckMark] = ImVec4(0.231f, 0.510f, 0.965f, 1.00f);
        c[ImGuiCol_PlotHistogram] = ImVec4(0.231f, 0.510f, 0.965f, 1.00f);  // Indigo-Blue #3B82F6
        c[ImGuiCol_PlotLines] = ImVec4(0.063f, 0.725f, 0.506f, 1.00f);      // Emerald #10B981
        c[ImGuiCol_TableHeaderBg] = ImVec4(0.110f, 0.133f, 0.173f, 1.00f);
        c[ImGuiCol_TableBorderStrong] = ImVec4(0.188f, 0.216f, 0.263f, 1.00f);
        c[ImGuiCol_TableBorderLight] = ImVec4(0.145f, 0.169f, 0.212f, 0.70f);
        c[ImGuiCol_TableRowBg] = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
        c[ImGuiCol_TableRowBgAlt] = ImVec4(0.106f, 0.129f, 0.169f, 0.45f);
        c[ImGuiCol_ScrollbarBg] = ImVec4(0.07f, 0.08f, 0.11f, 0.60f);
        c[ImGuiCol_ScrollbarGrab] = ImVec4(0.25f, 0.29f, 0.36f, 1.00f);
        c[ImGuiCol_ScrollbarGrabHovered] = ImVec4(0.35f, 0.40f, 0.49f, 1.00f);
    } else {
        // Modern Light (macOS Sonoma / Windows 11 Mica inspired)
        c[ImGuiCol_Text] = ImVec4(0.122f, 0.137f, 0.157f, 1.00f);           // #1F2328
        c[ImGuiCol_TextDisabled] = ImVec4(0.396f, 0.427f, 0.463f, 1.00f);   // #656D76
        c[ImGuiCol_WindowBg] = ImVec4(0.957f, 0.965f, 0.976f, 1.00f);       // #F4F6F9
        c[ImGuiCol_ChildBg] = ImVec4(1.000f, 1.000f, 1.000f, 1.00f);        // #FFFFFF
        c[ImGuiCol_PopupBg] = ImVec4(1.000f, 1.000f, 1.000f, 0.98f);
        c[ImGuiCol_Border] = ImVec4(0.816f, 0.843f, 0.871f, 1.00f);         // #D0D7DE
        c[ImGuiCol_FrameBg] = ImVec4(0.965f, 0.973f, 0.980f, 1.00f);
        c[ImGuiCol_FrameBgHovered] = ImVec4(0.918f, 0.933f, 0.949f, 1.00f);
        c[ImGuiCol_FrameBgActive] = ImVec4(0.878f, 0.902f, 0.929f, 1.00f);
        c[ImGuiCol_Button] = ImVec4(0.945f, 0.957f, 0.969f, 1.00f);
        c[ImGuiCol_ButtonHovered] = ImVec4(0.886f, 0.910f, 0.937f, 1.00f);
        c[ImGuiCol_ButtonActive] = ImVec4(0.835f, 0.867f, 0.902f, 1.00f);
        c[ImGuiCol_Header] = ImVec4(0.878f, 0.925f, 0.988f, 1.00f);
        c[ImGuiCol_HeaderHovered] = ImVec4(0.800f, 0.882f, 0.984f, 1.00f);
        c[ImGuiCol_HeaderActive] = ImVec4(0.145f, 0.388f, 0.922f, 0.25f);
        c[ImGuiCol_Separator] = ImVec4(0.847f, 0.871f, 0.894f, 1.00f);
        c[ImGuiCol_PlotHistogram] = ImVec4(0.145f, 0.388f, 0.922f, 1.00f);  // #2563EB
        c[ImGuiCol_PlotLines] = ImVec4(0.020f, 0.588f, 0.412f, 1.00f);      // #059669
        c[ImGuiCol_TableHeaderBg] = ImVec4(0.957f, 0.965f, 0.976f, 1.00f);
        c[ImGuiCol_TableBorderStrong] = ImVec4(0.816f, 0.843f, 0.871f, 1.00f);
        c[ImGuiCol_TableBorderLight] = ImVec4(0.898f, 0.914f, 0.929f, 1.00f);
        c[ImGuiCol_TableRowBgAlt] = ImVec4(0.976f, 0.980f, 0.988f, 1.00f);
    }
}

ImVec4 status_color(copy_commando::ItemStatus st, bool dark) {
    using namespace copy_commando;
    switch (st) {
        case ItemStatus::Done:
        case ItemStatus::Verified:
            return dark ? ImVec4(0.063f, 0.725f, 0.506f, 1.0f) : ImVec4(0.020f, 0.588f, 0.412f, 1.0f);
        case ItemStatus::Copying:
        case ItemStatus::Verifying:
            return dark ? ImVec4(0.220f, 0.741f, 0.973f, 1.0f) : ImVec4(0.012f, 0.412f, 0.631f, 1.0f);
        case ItemStatus::Skipped:
        case ItemStatus::Canceled:
            return dark ? ImVec4(0.961f, 0.620f, 0.043f, 1.0f) : ImVec4(0.706f, 0.325f, 0.035f, 1.0f);
        case ItemStatus::Failed:
        case ItemStatus::HashMismatch:
            return dark ? ImVec4(0.957f, 0.247f, 0.369f, 1.0f) : ImVec4(0.882f, 0.114f, 0.282f, 1.0f);
        case ItemStatus::Queued:
        default:
            return dark ? ImVec4(0.580f, 0.639f, 0.722f, 1.0f) : ImVec4(0.392f, 0.455f, 0.545f, 1.0f);
    }
}

void draw_status_pill(copy_commando::ItemStatus st, bool dark) {
    ImVec4 col = status_color(st, dark);
    ImVec4 bg = ImVec4(col.x, col.y, col.z, dark ? 0.18f : 0.14f);
    ImGui::PushStyleColor(ImGuiCol_Button, bg);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, bg);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, bg);
    ImGui::PushStyleColor(ImGuiCol_Text, col);
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(col.x, col.y, col.z, 0.45f));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 12.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(8.0f, 2.0f));
    ImGui::SmallButton(copy_commando::item_status_label(st));
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(5);
}

void draw_led_progress_bar(float fraction, bool is_verifying, bool dark) {
    fraction = std::clamp(fraction, 0.0f, 1.0f);
    constexpr int kSegments = 10;
    constexpr float kSegW = 5.5f;
    constexpr float kSegH = 13.0f;
    constexpr float kGap = 2.5f;

    ImVec2 p = ImGui::GetCursorScreenPos();
    p.y += 2.0f;
    ImDrawList* dl = ImGui::GetWindowDrawList();

    float exact_lit = fraction * static_cast<float>(kSegments);
    int full_lit = static_cast<int>(exact_lit);
    float pulse = 0.65f + 0.35f * std::sin(static_cast<float>(ImGui::GetTime()) * 6.0f);

    ImVec4 base_col = is_verifying
                          ? (dark ? ImVec4(0.063f, 0.850f, 0.560f, 1.0f) : ImVec4(0.020f, 0.620f, 0.420f, 1.0f))
                          : (dark ? ImVec4(0.220f, 0.780f, 1.000f, 1.0f) : ImVec4(0.080f, 0.480f, 0.920f, 1.0f));
    ImU32 off_col = dark ? IM_COL32(50, 58, 72, 180) : IM_COL32(205, 213, 224, 220);

    for (int i = 0; i < kSegments; ++i) {
        float x0 = p.x + i * (kSegW + kGap);
        float x1 = x0 + kSegW;
        ImU32 col = off_col;
        if (i < full_lit) {
            col = ImGui::ColorConvertFloat4ToU32(base_col);
        } else if (i == full_lit && fraction < 1.0f) {
            ImVec4 active = ImVec4(base_col.x, base_col.y, base_col.z, pulse);
            col = ImGui::ColorConvertFloat4ToU32(active);
        }
        dl->AddRectFilled(ImVec2(x0, p.y), ImVec2(x1, p.y + kSegH), col, 2.0f);
    }

    float total_w = kSegments * kSegW + (kSegments - 1) * kGap;
    ImGui::Dummy(ImVec2(total_w, kSegH + 4.0f));
    ImGui::SameLine(0.0f, 6.0f);
    ImGui::TextColored(base_col, "%d%%", static_cast<int>(fraction * 100.0f));
}

struct AppState {
    std::vector<std::string> sources;
    char dest_buf[2048]{0};
    std::vector<std::string> recent_destinations;

    int operation_idx{0};   // 0=Copy, 1=Move
    int verify_idx{1};      // 0=Off, 1=CRC32, 2=SHA-256
    int mode_idx{0};        // 0=Auto, 1=Sync, 2=Async
    int on_exist_idx{0};    // 0=Overwrite, 1=If Newer, 2=Skip, 3=Rename
    int buffer_idx{1};      // 0=256KB, 1=1MB (default), 2=4MB, 3=8MB, 4=16MB
    bool dark_theme{true};
    bool compact_mode{false};
    int saved_win_w{1040};
    int saved_win_h{760};
    bool ctx_menu_installed{false};
    bool auto_close{false};
    bool should_auto_close{false};

    int filter_idx{0};
    char search_buf[256]{0};

    std::shared_ptr<copy_commando::CopyEngine> engine;
    std::thread worker;
    std::atomic<bool> running{false};
    std::atomic<bool> has_run{false};

    std::mutex ui_mutex;
    copy_commando::ProgressSnapshot progress;
    copy_commando::CopyStats last_stats;
    std::string status_banner{"Ready — drag & drop files/folders or click Add"};
    std::string toast_banner;
    std::string error_banner;

    std::chrono::steady_clock::time_point run_start;
    std::chrono::steady_clock::time_point last_sample_time;
    std::chrono::steady_clock::time_point pause_start;
    bool was_paused{false};
    double paused_total_sec{0.0};
    double frozen_elapsed_sec{0.0};
    std::deque<std::pair<std::chrono::steady_clock::time_point, uint64_t>> speed_window;
    double current_mbps{0.0};
    std::array<float, 120> speed_history{};
    size_t speed_history_offset{0};

    std::vector<copy_commando::CopyItem> cached_items;
    std::chrono::steady_clock::time_point last_items_refresh;

    void add_source_unique(const std::string& path) {
        if (path.empty()) return;
        if (std::find(sources.begin(), sources.end(), path) == sources.end()) {
            sources.push_back(path);
        }
    }

    copy_commando::CopyOptions build_options() const {
        using namespace copy_commando;
        CopyOptions opt;
        opt.operation = (operation_idx == 1) ? Operation::Move : Operation::Copy;
        if (verify_idx == 1) opt.verify = VerifyAlgorithm::CRC32;
        else if (verify_idx == 2) opt.verify = VerifyAlgorithm::SHA256;
        else opt.verify = VerifyAlgorithm::None;

        if (mode_idx == 1) opt.mode = CopyMode::Sync;
        else if (mode_idx == 2) opt.mode = CopyMode::Async;
        else opt.mode = CopyMode::Auto;

        if (on_exist_idx == 1) opt.on_exist = ExistPolicy::OverwriteIfNewer;
        else if (on_exist_idx == 2) opt.on_exist = ExistPolicy::Skip;
        else if (on_exist_idx == 3) opt.on_exist = ExistPolicy::Rename;
        else opt.on_exist = ExistPolicy::Overwrite;

        constexpr size_t kBufSizes[] = {
            256 * 1024, 1024 * 1024, 4 * 1024 * 1024, 8 * 1024 * 1024, 16 * 1024 * 1024};
        opt.buffer_size_bytes = kBufSizes[std::clamp(buffer_idx, 0, 4)];
        opt.queue_depth = std::max<size_t>(16, (64 * 1024 * 1024) / opt.buffer_size_bytes);
        opt.quiet = true;
        return opt;
    }

    void join_worker_if_needed() {
        if (worker.joinable()) {
            worker.join();
        }
    }

    void start_transfer(bool is_retry) {
        if (running.load()) return;
        join_worker_if_needed();

        std::string dest_str(dest_buf);
        if (!is_retry) {
            if (sources.empty()) {
                error_banner = "Please add at least one source file or folder.";
                return;
            }
            if (dest_str.empty()) {
                error_banner = "Please select a destination folder.";
                return;
            }
            recent_destinations = copy_commando::shell::record_recent_destination(dest_str);
        } else if (!engine) {
            return;
        }

        error_banner.clear();
        toast_banner.clear();
        should_auto_close = false;
        speed_history.fill(0.0f);
        speed_history_offset = 0;
        speed_window.clear();
        current_mbps = 0.0;
        was_paused = false;
        paused_total_sec = 0.0;
        frozen_elapsed_sec = 0.0;
        run_start = std::chrono::steady_clock::now();
        last_sample_time = run_start;
        speed_window.emplace_back(run_start, 0);
        running.store(true);
        has_run.store(true);

        std::vector<std::filesystem::path> src_paths;
        for (const auto& s : sources) src_paths.emplace_back(s);
        std::filesystem::path dst_path(dest_str);
        auto opts = build_options();

        if (!is_retry) {
            engine = std::make_shared<copy_commando::CopyEngine>(opts);
        }

        auto eng = engine;
        worker = std::thread([this, eng, src_paths, dst_path, is_retry]() {
            try {
                if (!is_retry) {
                    {
                        std::lock_guard<std::mutex> lock(ui_mutex);
                        status_banner = "Scanning files and preparing transfer...";
                    }
                    eng->prepare_multi(src_paths, dst_path);
                    {
                        std::lock_guard<std::mutex> lock(ui_mutex);
                        last_stats = eng->stats();
                        cached_items = eng->items_snapshot();
                    }
                }

                auto cb = [this](const copy_commando::ProgressSnapshot& snap) {
                    std::lock_guard<std::mutex> lock(ui_mutex);
                    progress = snap;
                    status_banner = snap.phase;
                };

                auto stats = is_retry ? eng->retry_failed(cb) : eng->execute(cb);
                {
                    std::lock_guard<std::mutex> lock(ui_mutex);
                    last_stats = stats;
                    cached_items = eng->items_snapshot();
                    if (stats.canceled) {
                        status_banner = "Transfer canceled.";
                    } else if (stats.failed_files > 0) {
                        status_banner = "Completed with " + std::to_string(stats.failed_files) + " error(s).";
                    } else {
                        status_banner = "Transfer completed successfully!";
                        if (auto_close) {
                            should_auto_close = true;
                        }
                    }
                }
            } catch (const std::exception& ex) {
                std::lock_guard<std::mutex> lock(ui_mutex);
                error_banner = ex.what();
                status_banner = "Transfer failed.";
            }
            running.store(false);
        });
    }
};

AppState* g_app = nullptr;

void drop_callback(GLFWwindow* /*window*/, int count, const char** paths) {
    if (!g_app || count <= 0) return;

    std::vector<std::filesystem::path> dropped;
    for (int i = 0; i < count; ++i) {
        if (paths[i] && paths[i][0] != '\0') {
            dropped.emplace_back(paths[i]);
            g_app->add_source_unique(paths[i]);
        }
    }
    if (dropped.empty()) return;

    if (g_app->running.load() && g_app->engine) {
        size_t added = g_app->engine->enqueue_live(dropped);
        if (added > 0) {
            auto snap = g_app->engine->items_snapshot();
            std::lock_guard<std::mutex> lock(g_app->ui_mutex);
            g_app->cached_items = std::move(snap);
            g_app->progress.total_files = g_app->engine->stats().total_files;
            g_app->progress.total_bytes = g_app->engine->stats().total_bytes;
            g_app->toast_banner = "Added " + std::to_string(added) +
                                  " file(s) to active " +
                                  (g_app->operation_idx == 1 ? "Move" : "Copy") + " queue.";
        }
    }
}

void glfw_error_callback(int error, const char* description) {
    std::fprintf(stderr, "GLFW Error %d: %s\n", error, description);
}

} // namespace

int main(int argc, char* argv[]) {
    // Handle headless context menu install/uninstall flags immediately
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--install-context-menu") {
            auto res = copy_commando::shell::install_context_menu({});
            std::printf("%s\n", res.message.c_str());
            return res.ok ? 0 : 1;
        }
        if (a == "--uninstall-context-menu") {
            auto res = copy_commando::shell::uninstall_context_menu();
            std::printf("%s\n", res.message.c_str());
            return res.ok ? 0 : 1;
        }
    }

    // Parse launch command before initializing GLFW so a secondary launch hands off
    // to the already-running instance and exits immediately (zero duplicate Dock/Taskbar icons!)
    copy_commando::shell::InstanceCommand launch_cmd;
    launch_cmd.kind = "open";
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--action" && i + 1 < argc) {
            std::string act = argv[++i];
            launch_cmd.kind = (act == "move") ? "move" : "copy";
        } else if (a == "--paste" && i + 1 < argc) {
            launch_cmd.kind = "paste";
            launch_cmd.paths.push_back(argv[++i]);
        } else if (!a.empty() && a[0] != '-') {
            launch_cmd.paths.push_back(a);
        }
    }

    if (!copy_commando::shell::acquire_single_instance_lock()) {
        copy_commando::shell::send_command_to_running_instance(launch_cmd);
        return 0;
    }

    glfwSetErrorCallback(glfw_error_callback);
    if (!glfwInit()) {
        copy_commando::shell::release_single_instance_lock();
        return 1;
    }

    NFD_Init();

#ifdef __APPLE__
    const char* glsl_version = "#version 150";
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 2);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE);
    glfwWindowHint(GLFW_COCOA_RETINA_FRAMEBUFFER, GLFW_TRUE);
#else
    const char* glsl_version = "#version 130";
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 0);
#endif
    glfwWindowHint(GLFW_SCALE_TO_MONITOR, GLFW_TRUE);

    GLFWwindow* window = glfwCreateWindow(1040, 760, kAppTitle, nullptr, nullptr);
    if (!window) {
        NFD_Quit();
        glfwTerminate();
        return 1;
    }
    glfwMakeContextCurrent(window);
    glfwSwapInterval(1);

    float xscale = 1.0f, yscale = 1.0f;
    glfwGetWindowContentScale(window, &xscale, &yscale);
    float dpi_scale = std::max(xscale, yscale);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.IniFilename = nullptr;

    FontSet fonts = load_modern_fonts(io, dpi_scale);

    AppState app;
    g_app = &app;
    app.ctx_menu_installed = copy_commando::shell::is_context_menu_installed();
    app.recent_destinations = copy_commando::shell::load_recent_destinations();
    apply_modern_theme(app.dark_theme);

    auto apply_command = [&](const copy_commando::shell::InstanceCommand& cmd, bool is_incoming) {
        if (app.running.load()) {
            if ((cmd.kind == "copy" || cmd.kind == "move") && !cmd.paths.empty() && app.engine) {
                std::vector<std::filesystem::path> dropped;
                for (const auto& p : cmd.paths) {
                    dropped.emplace_back(p);
                    app.add_source_unique(p);
                }
                size_t added = app.engine->enqueue_live(dropped);
                if (added > 0) {
                    auto snap = app.engine->items_snapshot();
                    std::lock_guard<std::mutex> lock(app.ui_mutex);
                    app.cached_items = std::move(snap);
                    app.progress.total_files = app.engine->stats().total_files;
                    app.progress.total_bytes = app.engine->stats().total_bytes;
                    app.toast_banner = "Added " + std::to_string(added) +
                                       " file(s) to active " +
                                       (app.operation_idx == 1 ? "Move" : "Copy") + " queue.";
                }
            } else {
                app.toast_banner = "A transfer is in progress. Drop files onto the window to add them to the queue.";
            }
            return;
        }
        if (cmd.kind == "paste") {
            if (!cmd.paths.empty()) {
                std::strncpy(app.dest_buf, cmd.paths.front().c_str(), sizeof(app.dest_buf) - 1);
                app.dest_buf[sizeof(app.dest_buf) - 1] = '\0';
            }
            auto staged = copy_commando::shell::load_staged_transfer();
            app.operation_idx = staged.is_move ? 1 : 0;
            app.sources.clear();
            for (const auto& s : staged.sources) {
                app.add_source_unique(s);
            }
            if (!staged.sources.empty()) {
                app.toast_banner = "Loaded " + std::to_string(staged.sources.size()) +
                                   " staged item(s) for " + (staged.is_move ? "Move" : "Copy") +
                                   ". Click Start to begin.";
            }
        } else if (cmd.kind == "copy" || cmd.kind == "move") {
            app.operation_idx = (cmd.kind == "move") ? 1 : 0;
            if (is_incoming && app.has_run.load()) {
                app.sources.clear();
            }
            for (const auto& p : cmd.paths) {
                app.add_source_unique(p);
            }
            if (!app.sources.empty()) {
                copy_commando::shell::save_staged_transfer({app.operation_idx == 1, app.sources});
                app.toast_banner = "Staged " + std::to_string(app.sources.size()) +
                                   " item(s). Pick a destination here, or right-click any folder -> Paste with CopyPlus.";
            }
        } else if (!cmd.paths.empty()) {
            if (is_incoming && app.has_run.load()) {
                app.sources.clear();
            }
            for (size_t i = 0; i < cmd.paths.size(); ++i) {
                if (i + 1 == cmd.paths.size() && cmd.paths.size() >= 2) {
                    std::strncpy(app.dest_buf, cmd.paths[i].c_str(), sizeof(app.dest_buf) - 1);
                    app.dest_buf[sizeof(app.dest_buf) - 1] = '\0';
                } else {
                    app.add_source_unique(cmd.paths[i]);
                }
            }
        }
        // Auto-select most recent destination if Destination is still empty
        if (app.dest_buf[0] == '\0' && !app.recent_destinations.empty()) {
            std::strncpy(app.dest_buf, app.recent_destinations.front().c_str(), sizeof(app.dest_buf) - 1);
            app.dest_buf[sizeof(app.dest_buf) - 1] = '\0';
        }
    };

    apply_command(launch_cmd, false);

    glfwSetDropCallback(window, drop_callback);

    ImGui_ImplGlfw_InitForOpenGL(window, true);
    ImGui_ImplOpenGL3_Init(glsl_version);

    auto last_inbox_poll = std::chrono::steady_clock::now();

    while (!glfwWindowShouldClose(window)) {
        glfwPollEvents();

        auto now = std::chrono::steady_clock::now();

        // Check if auto-close was requested upon clean completion
        if (app.should_auto_close && !app.running.load()) {
            glfwSetWindowShouldClose(window, GLFW_TRUE);
        }

        // Poll single-instance inbox every 150ms for new right-click commands
        if (std::chrono::duration<double, std::milli>(now - last_inbox_poll).count() >= 150.0) {
            last_inbox_poll = now;
            auto incoming = copy_commando::shell::poll_instance_commands();
            if (!incoming.empty()) {
                for (const auto& cmd : incoming) {
                    apply_command(cmd, true);
                }
                glfwRestoreWindow(window);
                glfwShowWindow(window);
                glfwFocusWindow(window);
                glfwRequestWindowAttention(window);
            }
        }

        if (app.running.load()) {
            bool currently_paused = app.engine && app.engine->is_paused();
            if (currently_paused) {
                if (!app.was_paused) {
                    app.was_paused = true;
                    app.pause_start = now;
                    app.frozen_elapsed_sec =
                        std::max(0.0, std::chrono::duration<double>(now - app.run_start).count() - app.paused_total_sec);
                }
            } else {
                if (app.was_paused) {
                    app.paused_total_sec += std::chrono::duration<double>(now - app.pause_start).count();
                    app.was_paused = false;
                    uint64_t cur_bytes = 0;
                    {
                        std::lock_guard<std::mutex> lock(app.ui_mutex);
                        cur_bytes = app.progress.bytes_written;
                    }
                    app.speed_window.clear();
                    app.speed_window.emplace_back(now, cur_bytes);
                    app.last_sample_time = now;
                }

                double dt = std::chrono::duration<double>(now - app.last_sample_time).count();
                if (dt >= 0.25) {
                    uint64_t cur_bytes = 0;
                    {
                        std::lock_guard<std::mutex> lock(app.ui_mutex);
                        cur_bytes = app.progress.bytes_written;
                    }
                    app.speed_window.emplace_back(now, cur_bytes);
                    while (app.speed_window.size() > 2 &&
                           std::chrono::duration<double>(now - app.speed_window.front().first).count() > 2.5) {
                        app.speed_window.pop_front();
                    }
                    double win_dt = std::chrono::duration<double>(now - app.speed_window.front().first).count();
                    uint64_t win_bytes = (cur_bytes >= app.speed_window.front().second)
                                             ? (cur_bytes - app.speed_window.front().second)
                                             : 0;
                    double win_mbps = (win_dt > 0.05)
                                          ? (static_cast<double>(win_bytes) / (1024.0 * 1024.0)) / win_dt
                                          : 0.0;
                    if (app.current_mbps <= 0.001) {
                        app.current_mbps = win_mbps;
                    } else {
                        app.current_mbps = 0.65 * app.current_mbps + 0.35 * win_mbps;
                    }
                    app.last_sample_time = now;
                    app.speed_history[app.speed_history_offset] = static_cast<float>(app.current_mbps);
                    app.speed_history_offset = (app.speed_history_offset + 1) % app.speed_history.size();
                }
            }

            double items_dt = std::chrono::duration<double>(now - app.last_items_refresh).count();
            if (items_dt >= 0.2 && app.engine) {
                auto snap = app.engine->items_snapshot();
                std::lock_guard<std::mutex> lock(app.ui_mutex);
                app.cached_items = std::move(snap);
                app.last_items_refresh = now;
            }
        }

        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();

        const ImGuiViewport* vp = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(vp->WorkPos);
        ImGui::SetNextWindowSize(vp->WorkSize);

        ImGuiWindowFlags root_flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                      ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                                      ImGuiWindowFlags_NoBringToFrontOnFocus;

        ImGui::Begin("CopyPlusMain", nullptr, root_flags);

        bool is_running = app.running.load();

        auto toggle_compact_mode = [&]() {
            if (!app.compact_mode) {
                glfwGetWindowSize(window, &app.saved_win_w, &app.saved_win_h);
                app.compact_mode = true;
                glfwSetWindowSize(window, 640, 215);
            } else {
                app.compact_mode = false;
                glfwSetWindowSize(window, std::max(860, app.saved_win_w), std::max(640, app.saved_win_h));
            }
        };

        // Right-click anywhere on window background / header for quick Compact/Expanded & Theme menu
        if (ImGui::BeginPopupContextWindow("MainWinCtx",
                                           ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems)) {
            if (ImGui::MenuItem(app.compact_mode ? "Expanded View" : "Compact View")) {
                toggle_compact_mode();
            }
            if (ImGui::MenuItem(app.dark_theme ? "Switch to Light Theme" : "Switch to Dark Theme")) {
                app.dark_theme = !app.dark_theme;
                apply_modern_theme(app.dark_theme);
            }
            ImGui::Separator();
            if (ImGui::MenuItem(app.ctx_menu_installed ? "Remove OS Right-Click Menu" : "Install OS Right-Click Menu")) {
                auto res = app.ctx_menu_installed
                               ? copy_commando::shell::uninstall_context_menu()
                               : copy_commando::shell::install_context_menu({});
                app.ctx_menu_installed = copy_commando::shell::is_context_menu_installed();
                app.toast_banner = res.message;
            }
            ImGui::EndPopup();
        }

        // === HEADER BAR (Double-click anywhere on header to toggle Compact Mode!) ===
        ImVec2 hdr_start = ImGui::GetCursorScreenPos();
        if (fonts.title) ImGui::PushFont(fonts.title);
        ImGui::Text("CopyPlus");
        if (fonts.title) ImGui::PopFont();
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        if (app.compact_mode) {
            ImGui::TextDisabled("%s  •  Double-click to expand",
                                app.operation_idx == 1 ? "Move" : "Copy");
        } else {
            ImGui::TextDisabled("v2.3.1  •  Fast File Transfer");
        }

        if (!app.compact_mode) {
            float right_controls_w = 345.0f;
            ImGui::SameLine(std::max(300.0f, ImGui::GetWindowContentRegionMax().x - right_controls_w));

            if (app.ctx_menu_installed) {
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.063f, 0.725f, 0.506f, 1.0f));
            }
            if (ImGui::Button(app.ctx_menu_installed ? "Context Menu: ON" : "+ Context Menu")) {
                auto res = app.ctx_menu_installed
                               ? copy_commando::shell::uninstall_context_menu()
                               : copy_commando::shell::install_context_menu({});
                app.ctx_menu_installed = copy_commando::shell::is_context_menu_installed();
                app.toast_banner = res.message;
            }
            if (app.ctx_menu_installed) {
                ImGui::PopStyleColor();
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Install or remove OS right-click menu (Windows Explorer / macOS Finder / Linux)");
            }

            ImGui::SameLine();
            if (ImGui::Button("Compact")) {
                toggle_compact_mode();
            }
            ImGui::SameLine();
            if (ImGui::Button(app.dark_theme ? "Light" : "Dark")) {
                app.dark_theme = !app.dark_theme;
                apply_modern_theme(app.dark_theme);
            }
        } else {
            float right_compact_w = 240.0f;
            ImGui::SameLine(std::max(240.0f, ImGui::GetWindowContentRegionMax().x - right_compact_w));
            bool can_pause_c = is_running && app.engine != nullptr;
            bool is_paused_c = can_pause_c && app.engine->is_paused();
            ImGui::BeginDisabled(!can_pause_c);
            if (ImGui::SmallButton(is_paused_c ? "Resume" : "Pause")) {
                if (is_paused_c) app.engine->resume();
                else app.engine->pause();
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("Cancel")) {
                app.engine->cancel();
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::SmallButton("Expand")) {
                toggle_compact_mode();
            }
        }

        // Detect double-click on header bar strip (outside buttons)
        ImVec2 hdr_end = ImVec2(ImGui::GetWindowPos().x + ImGui::GetWindowSize().x,
                                hdr_start.y + ImGui::GetFrameHeight() + 6.0f);
        if (!ImGui::IsAnyItemHovered() &&
            ImGui::IsMouseHoveringRect(hdr_start, hdr_end) &&
            ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            toggle_compact_mode();
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        // Snapshot shared progress/stats once per frame
        bool has_failed = false;
        copy_commando::ProgressSnapshot prog;
        copy_commando::CopyStats st;
        std::string banner;
        std::string err_msg;
        {
            std::lock_guard<std::mutex> lock(app.ui_mutex);
            prog = app.progress;
            st = app.last_stats;
            banner = app.status_banner;
            err_msg = app.error_banner;
            for (const auto& it : app.cached_items) {
                if (it.status == copy_commando::ItemStatus::Failed ||
                    it.status == copy_commando::ItemStatus::HashMismatch ||
                    it.status == copy_commando::ItemStatus::Canceled) {
                    has_failed = true;
                    break;
                }
            }
        }

        bool can_pause = is_running && app.engine != nullptr;
        bool is_paused = can_pause && app.engine->is_paused();

        // === COMPACT MINI VIEW (Essential info only) ===
        if (app.compact_mode) {
            float file_frac = (prog.current_file_size > 0)
                                  ? static_cast<float>(prog.current_file_bytes) / static_cast<float>(prog.current_file_size)
                                  : (is_running ? 0.0f : (app.has_run.load() ? 1.0f : 0.0f));
            float total_frac = (prog.total_bytes > 0)
                                   ? static_cast<float>(prog.bytes_written) / static_cast<float>(prog.total_bytes)
                                   : (is_running ? 0.0f : (app.has_run.load() ? 1.0f : 0.0f));
            file_frac = std::clamp(file_frac, 0.0f, 1.0f);
            total_frac = std::clamp(total_frac, 0.0f, 1.0f);

            std::string active_label = (!prog.current_file.empty() && is_running)
                                           ? (prog.phase + ": " + prog.current_file)
                                           : banner;
            if (active_label.size() > 54) {
                active_label = active_label.substr(0, 51) + "...";
            }

            ImGui::TextUnformatted(active_label.c_str());
            if (is_running) {
                ImGui::SameLine(std::max(280.0f, ImGui::GetContentRegionAvail().x - 110.0f));
                draw_led_progress_bar(file_frac, prog.phase == "Verifying", app.dark_theme);
            }

            char file_overlay[128];
            if (prog.current_file_size > 0 && is_running) {
                std::snprintf(file_overlay, sizeof(file_overlay), "%.1f%%  (%s / %s)",
                              file_frac * 100.0f,
                              format_bytes(prog.current_file_bytes).c_str(),
                              format_bytes(prog.current_file_size).c_str());
            } else {
                std::snprintf(file_overlay, sizeof(file_overlay), "%.1f%%", file_frac * 100.0f);
            }

            char total_overlay[256];
            std::snprintf(total_overlay, sizeof(total_overlay), "Total: %.1f%%  (%s / %s)  •  %llu / %llu files",
                          total_frac * 100.0f,
                          format_bytes(prog.bytes_written).c_str(),
                          format_bytes(prog.total_bytes).c_str(),
                          static_cast<unsigned long long>(prog.files_done),
                          static_cast<unsigned long long>(prog.total_files));

            ImGui::ProgressBar(file_frac, ImVec2(-1.0f, 22.0f), file_overlay);
            ImGui::ProgressBar(total_frac, ImVec2(-1.0f, 24.0f), total_overlay);

            double elapsed = 0.0;
            if (app.has_run.load()) {
                if (is_running) {
                    elapsed = is_paused
                                  ? app.frozen_elapsed_sec
                                  : std::max(0.0, std::chrono::duration<double>(now - app.run_start).count() - app.paused_total_sec);
                } else {
                    elapsed = (st.copy_ms + st.verify_ms) / 1000.0;
                }
            }
            double avg_mbps = (elapsed > 0.05 && prog.bytes_written > 0)
                                  ? (static_cast<double>(prog.bytes_written) / (1024.0 * 1024.0)) / elapsed
                                  : 0.0;
            double display_mbps = is_running ? (is_paused ? 0.0 : app.current_mbps) : avg_mbps;
            double eta_rate = (app.current_mbps > 0.1) ? app.current_mbps : avg_mbps;
            double eta = (is_running && !is_paused && eta_rate > 0.01 && prog.total_bytes > prog.bytes_written)
                             ? (static_cast<double>(prog.total_bytes - prog.bytes_written) / (1024.0 * 1024.0)) / eta_rate
                             : 0.0;

            ImGui::Spacing();
            if (fonts.bold) ImGui::PushFont(fonts.bold);
            if (is_paused) {
                ImGui::Text("PAUSED   •   Elapsed: %s   •   %s",
                            format_duration(elapsed).c_str(),
                            st.used_async ? "Async" : "Sync");
            } else {
                ImGui::Text("Speed: %.1f MB/s   •   Elapsed: %s   •   ETA: %s   •   %s",
                            display_mbps,
                            format_duration(elapsed).c_str(),
                            is_running ? format_duration(eta).c_str() : "00:00",
                            st.used_async ? "Async" : "Sync");
            }
            if (fonts.bold) ImGui::PopFont();
            ImGui::TextDisabled("Dest: %s", app.dest_buf[0] ? app.dest_buf : "-");

            ImGui::End();
            ImGui::Render();
            int display_w = 0, display_h = 0;
            glfwGetFramebufferSize(window, &display_w, &display_h);
            glViewport(0, 0, display_w, display_h);
            if (app.dark_theme) glClearColor(0.055f, 0.067f, 0.090f, 1.0f);
            else glClearColor(0.957f, 0.965f, 0.976f, 1.0f);
            glClear(GL_COLOR_BUFFER_BIT);
            ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
            glfwSwapBuffers(window);
            continue;
        }

        // === SOURCE & DESTINATION CARD ===
        ImGui::BeginDisabled(is_running);

        if (fonts.bold) ImGui::PushFont(fonts.bold);
        ImGui::Text("Sources (%zu)", app.sources.size());
        if (fonts.bold) ImGui::PopFont();
        ImGui::SameLine();
        if (ImGui::SmallButton("+ Add Files")) {
            const nfdpathset_t* out_paths = nullptr;
            if (NFD_OpenDialogMultiple(&out_paths, nullptr, 0, nullptr) == NFD_OKAY && out_paths) {
                nfdpathsetsize_t num = 0;
                NFD_PathSet_GetCount(out_paths, &num);
                for (nfdpathsetsize_t i = 0; i < num; ++i) {
                    nfdchar_t* p = nullptr;
                    if (NFD_PathSet_GetPath(out_paths, i, &p) == NFD_OKAY && p) {
                        app.add_source_unique(p);
                        NFD_PathSet_FreePath(p);
                    }
                }
                NFD_PathSet_Free(out_paths);
            }
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("+ Add Folder")) {
            nfdchar_t* out_path = nullptr;
            if (NFD_PickFolder(&out_path, nullptr) == NFD_OKAY && out_path) {
                app.add_source_unique(out_path);
                NFD_FreePath(out_path);
            }
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("Clear")) {
            app.sources.clear();
        }
        ImGui::SameLine();
        ImGui::TextDisabled("Drag & drop files/folders anywhere (right-click items for options)");

        ImGui::BeginChild("SourcesList", ImVec2(0, 80.0f), true);
        if (app.sources.empty()) {
            ImGui::TextDisabled("No sources added yet. Drop files or folders here, or use + Add Files / + Add Folder.");
        } else {
            int remove_idx = -1;
            for (int i = 0; i < static_cast<int>(app.sources.size()); ++i) {
                ImGui::PushID(i);
                if (ImGui::SmallButton("x")) {
                    remove_idx = i;
                }
                ImGui::SameLine();
                ImGui::Selectable(app.sources[i].c_str(), false);
                if (ImGui::BeginPopupContextItem("SrcCtx")) {
                    if (ImGui::MenuItem("Copy Path")) {
                        ImGui::SetClipboardText(app.sources[i].c_str());
                    }
                    if (ImGui::MenuItem("Reveal in File Manager")) {
                        copy_commando::shell::reveal_in_file_manager(app.sources[i]);
                    }
                    ImGui::Separator();
                    if (ImGui::MenuItem("Remove")) {
                        remove_idx = i;
                    }
                    ImGui::EndPopup();
                }
                ImGui::PopID();
            }
            if (remove_idx >= 0) {
                app.sources.erase(app.sources.begin() + remove_idx);
            }
        }
        ImGui::EndChild();

        ImGui::Spacing();
        ImGui::AlignTextToFramePadding();
        if (fonts.bold) ImGui::PushFont(fonts.bold);
        ImGui::Text("Destination");
        if (fonts.bold) ImGui::PopFont();
        ImGui::SameLine();

        float browse_w = 105.0f;
        float arrow_w = ImGui::GetFrameHeight();
        float avail_w = ImGui::GetContentRegionAvail().x;
        float input_w = std::max(140.0f, avail_w - browse_w - arrow_w - ImGui::GetStyle().ItemSpacing.x * 2.0f);

        ImVec2 input_pos = ImGui::GetCursorScreenPos();
        ImGui::SetNextItemWidth(input_w);
        ImGui::InputTextWithHint("##dest", "Select recent destination or type folder path...", app.dest_buf, sizeof(app.dest_buf));

        ImGui::SameLine(0.0f, 4.0f);
        if (ImGui::ArrowButton("##dest_recent_btn", ImGuiDir_Down)) {
            app.recent_destinations = copy_commando::shell::load_recent_destinations();
            ImGui::OpenPopup("RecentDestinationsPopup");
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Recent copy & move destinations (%zu)", app.recent_destinations.size());
        }

        ImGui::SetNextWindowPos(ImVec2(input_pos.x, input_pos.y + ImGui::GetFrameHeight() + 2.0f));
        ImGui::SetNextWindowSizeConstraints(ImVec2(input_w + arrow_w + 4.0f, 0.0f),
                                            ImVec2(input_w + arrow_w + 4.0f, 260.0f));
        if (ImGui::BeginPopup("RecentDestinationsPopup")) {
            if (app.recent_destinations.empty()) {
                ImGui::TextDisabled("No previous destinations yet.");
            } else {
                ImGui::TextDisabled("Recent Destinations");
                ImGui::Separator();
                std::string cur_dest(app.dest_buf);
                std::error_code ec;
                for (size_t i = 0; i < app.recent_destinations.size(); ++i) {
                    const auto& d = app.recent_destinations[i];
                    bool is_sel = (cur_dest == d);
                    bool exists = std::filesystem::exists(d, ec);
                    std::string label = exists ? d : (d + "  (offline)");
                    ImGui::PushID(static_cast<int>(i));
                    if (!exists) {
                        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                    }
                    if (ImGui::Selectable(label.c_str(), is_sel)) {
                        std::strncpy(app.dest_buf, d.c_str(), sizeof(app.dest_buf) - 1);
                        app.dest_buf[sizeof(app.dest_buf) - 1] = '\0';
                        ImGui::CloseCurrentPopup();
                    }
                    if (!exists) {
                        ImGui::PopStyleColor();
                    }
                    ImGui::PopID();
                }
                ImGui::Separator();
                if (ImGui::Selectable("Clear Recent History")) {
                    copy_commando::shell::clear_recent_destinations();
                    app.recent_destinations.clear();
                    ImGui::CloseCurrentPopup();
                }
            }
            ImGui::EndPopup();
        }

        ImGui::SameLine();
        if (ImGui::Button("Browse...", ImVec2(browse_w, 0.0f))) {
            nfdchar_t* out_path = nullptr;
            if (NFD_PickFolder(&out_path, nullptr) == NFD_OKAY && out_path) {
                std::strncpy(app.dest_buf, out_path, sizeof(app.dest_buf) - 1);
                app.dest_buf[sizeof(app.dest_buf) - 1] = '\0';
                app.recent_destinations = copy_commando::shell::record_recent_destination(out_path);
                NFD_FreePath(out_path);
            }
        }

        // Options Row
        const char* op_items[] = {"Copy", "Move"};
        const char* verify_items[] = {"Off", "CRC32", "SHA-256"};
        const char* mode_items[] = {"Auto", "Sync", "Async"};
        const char* exist_items[] = {"Overwrite", "If Newer", "Skip", "Rename"};
        const char* buf_items[] = {"256 KB", "1 MB", "4 MB", "8 MB", "16 MB"};

        ImGui::SetNextItemWidth(92.0f);
        ImGui::Combo("Action", &app.operation_idx, op_items, IM_ARRAYSIZE(op_items));
        ImGui::SameLine();
        ImGui::SetNextItemWidth(105.0f);
        ImGui::Combo("Verify", &app.verify_idx, verify_items, IM_ARRAYSIZE(verify_items));
        ImGui::SameLine();
        ImGui::SetNextItemWidth(92.0f);
        ImGui::Combo("Mode", &app.mode_idx, mode_items, IM_ARRAYSIZE(mode_items));
        ImGui::SameLine();
        ImGui::SetNextItemWidth(120.0f);
        ImGui::Combo("On Exist", &app.on_exist_idx, exist_items, IM_ARRAYSIZE(exist_items));
        ImGui::SameLine();
        ImGui::SetNextItemWidth(90.0f);
        ImGui::Combo("Buffer", &app.buffer_idx, buf_items, IM_ARRAYSIZE(buf_items));

        ImGui::EndDisabled();

        // === ACTION CONTROLS ===
        ImGui::Spacing();
        ImGui::BeginDisabled(is_running);
        ImVec4 accent = app.dark_theme ? ImVec4(0.231f, 0.510f, 0.965f, 1.0f)
                                       : ImVec4(0.145f, 0.388f, 0.922f, 1.0f);
        ImVec4 accent_hov = app.dark_theme ? ImVec4(0.376f, 0.647f, 0.980f, 1.0f)
                                           : ImVec4(0.231f, 0.510f, 0.965f, 1.0f);
        ImGui::PushStyleColor(ImGuiCol_Button, accent);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, accent_hov);
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
        if (ImGui::Button(app.operation_idx == 1 ? "Start Move" : "Start Copy", ImVec2(132.0f, 34.0f))) {
            app.start_transfer(false);
        }
        ImGui::PopStyleColor(3);
        ImGui::EndDisabled();

        ImGui::SameLine();
        ImGui::BeginDisabled(!can_pause);
        if (ImGui::Button(is_paused ? "Resume" : "Pause", ImVec2(92.0f, 34.0f))) {
            if (is_paused) app.engine->resume();
            else app.engine->pause();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(92.0f, 34.0f))) {
            app.engine->cancel();
        }
        ImGui::EndDisabled();

        ImGui::SameLine();
        ImGui::BeginDisabled(is_running || !has_failed);
        if (ImGui::Button("Retry Failed", ImVec2(115.0f, 34.0f))) {
            app.start_transfer(true);
        }
        ImGui::EndDisabled();

        ImGui::SameLine();
        ImGui::BeginDisabled(is_running || !app.engine || !app.has_run.load());
        if (ImGui::Button("Export Log", ImVec2(108.0f, 34.0f))) {
            nfdchar_t* save_path = nullptr;
            nfdfilteritem_t filters[2] = {{"CSV Report", "csv"}, {"Text Report", "txt"}};
            if (NFD_SaveDialog(&save_path, filters, 2, nullptr, "copyplus-report.csv") == NFD_OKAY && save_path) {
                std::string sp(save_path);
                bool is_csv = sp.size() >= 4 && sp.substr(sp.size() - 4) == ".csv";
                app.engine->export_report(sp, is_csv);
                app.toast_banner = "Exported report to: " + sp;
                NFD_FreePath(save_path);
            }
        }
        ImGui::EndDisabled();

        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::Checkbox("Auto-close", &app.auto_close);
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Automatically close CopyPlus when transfer finishes without errors");
        }

        if (!err_msg.empty()) {
            ImGui::TextColored(ImVec4(0.957f, 0.247f, 0.369f, 1.0f), "Error: %s", err_msg.c_str());
        } else if (!app.toast_banner.empty()) {
            ImGui::TextColored(ImVec4(0.063f, 0.725f, 0.506f, 1.0f), "%s", app.toast_banner.c_str());
        }

        // === LIVE PROGRESS & SPEED GRAPH CARD ===
        ImGui::Spacing();
        ImGui::BeginChild("ProgressCard", ImVec2(0, 174.0f), true,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

        float file_frac = (prog.current_file_size > 0)
                              ? static_cast<float>(prog.current_file_bytes) / static_cast<float>(prog.current_file_size)
                              : (is_running ? 0.0f : (app.has_run.load() ? 1.0f : 0.0f));
        float total_frac = (prog.total_bytes > 0)
                               ? static_cast<float>(prog.bytes_written) / static_cast<float>(prog.total_bytes)
                               : (is_running ? 0.0f : (app.has_run.load() ? 1.0f : 0.0f));
        file_frac = std::clamp(file_frac, 0.0f, 1.0f);
        total_frac = std::clamp(total_frac, 0.0f, 1.0f);

        std::string active_label = (!prog.current_file.empty() && is_running)
                                       ? (prog.phase + ": " + prog.current_file)
                                       : banner;
        if (active_label.size() > 74) {
            active_label = active_label.substr(0, 71) + "...";
        }

        char file_overlay[128];
        if (prog.current_file_size > 0 && is_running) {
            std::snprintf(file_overlay, sizeof(file_overlay), "%.1f%%  (%s / %s)",
                          file_frac * 100.0f,
                          format_bytes(prog.current_file_bytes).c_str(),
                          format_bytes(prog.current_file_size).c_str());
        } else {
            std::snprintf(file_overlay, sizeof(file_overlay), "%.1f%%", file_frac * 100.0f);
        }

        char total_overlay[256];
        std::snprintf(total_overlay, sizeof(total_overlay), "Total: %.1f%%  (%s / %s)  •  %llu / %llu files",
                      total_frac * 100.0f,
                      format_bytes(prog.bytes_written).c_str(),
                      format_bytes(prog.total_bytes).c_str(),
                      static_cast<unsigned long long>(prog.files_done),
                      static_cast<unsigned long long>(prog.total_files));

        float left_w = ImGui::GetContentRegionAvail().x * 0.62f;
        ImGui::BeginGroup();
        ImGui::TextUnformatted(active_label.c_str());
        ImGui::ProgressBar(file_frac, ImVec2(left_w, 24.0f), file_overlay);
        ImGui::ProgressBar(total_frac, ImVec2(left_w, 26.0f), total_overlay);

        double elapsed = 0.0;
        if (app.has_run.load()) {
            if (is_running) {
                elapsed = is_paused
                              ? app.frozen_elapsed_sec
                              : std::max(0.0, std::chrono::duration<double>(now - app.run_start).count() - app.paused_total_sec);
            } else {
                elapsed = (st.copy_ms + st.verify_ms) / 1000.0;
            }
        }
        double avg_mbps = (elapsed > 0.05 && prog.bytes_written > 0)
                              ? (static_cast<double>(prog.bytes_written) / (1024.0 * 1024.0)) / elapsed
                              : 0.0;
        double display_mbps = is_running ? (is_paused ? 0.0 : app.current_mbps) : avg_mbps;
        double eta_rate = (app.current_mbps > 0.1) ? app.current_mbps : avg_mbps;
        double eta = (is_running && !is_paused && eta_rate > 0.01 && prog.total_bytes > prog.bytes_written)
                         ? (static_cast<double>(prog.total_bytes - prog.bytes_written) / (1024.0 * 1024.0)) / eta_rate
                         : 0.0;

        ImGui::Spacing();
        if (fonts.bold) ImGui::PushFont(fonts.bold);
        if (is_paused) {
            ImGui::Text("PAUSED   •   Elapsed: %s   •   %s",
                        format_duration(elapsed).c_str(),
                        st.used_async ? "Async" : "Sync");
        } else {
            ImGui::Text("Speed: %.1f MB/s   •   Elapsed: %s   •   ETA: %s   •   %s",
                        display_mbps,
                        format_duration(elapsed).c_str(),
                        is_running ? format_duration(eta).c_str() : "00:00",
                        st.used_async ? "Async" : "Sync");
        }
        if (fonts.bold) ImGui::PopFont();
        ImGui::TextDisabled("Copied: %llu   •   Verified: %llu   •   Skipped: %llu   •   Failed: %llu",
                            static_cast<unsigned long long>(st.copied_files),
                            static_cast<unsigned long long>(st.verified_files),
                            static_cast<unsigned long long>(st.skipped_files),
                            static_cast<unsigned long long>(st.failed_files));
        ImGui::EndGroup();

        ImGui::SameLine();
        ImGui::BeginGroup();
        ImGui::TextDisabled("Throughput (MB/s)");
        float max_val = 10.0f;
        for (float v : app.speed_history) {
            if (v > max_val) max_val = v;
        }
        ImGui::PlotLines("##speedplot",
                         app.speed_history.data(),
                         static_cast<int>(app.speed_history.size()),
                         static_cast<int>(app.speed_history_offset),
                         nullptr,
                         0.0f,
                         max_val * 1.15f,
                         ImVec2(ImGui::GetContentRegionAvail().x, 122.0f));
        ImGui::EndGroup();

        ImGui::EndChild();

        // === EXPANDED FILE QUEUE TABLE ===
        {
            ImGui::Spacing();
            const char* filter_labels[] = {"All", "Active", "Done", "Failed", "Skipped"};
            for (int f = 0; f < 5; ++f) {
                if (f > 0) ImGui::SameLine();
                bool selected = (app.filter_idx == f);
                if (selected) {
                    ImGui::PushStyleColor(ImGuiCol_Button, accent);
                    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
                }
                if (ImGui::SmallButton(filter_labels[f])) {
                    app.filter_idx = f;
                }
                if (selected) {
                    ImGui::PopStyleColor(2);
                }
            }
            ImGui::SameLine();
            ImGui::SetNextItemWidth(240.0f);
            ImGui::InputTextWithHint("##search", "Search queue...", app.search_buf, sizeof(app.search_buf));

            std::vector<copy_commando::CopyItem> items_copy;
            {
                std::lock_guard<std::mutex> lock(app.ui_mutex);
                items_copy = app.cached_items;
            }

            std::string search_q = to_lower_copy(app.search_buf);

            ImGuiTableFlags tbl_flags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                                        ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY |
                                        ImGuiTableFlags_SizingStretchProp;
            if (ImGui::BeginTable("QueueTable", 6, tbl_flags, ImVec2(0, ImGui::GetContentRegionAvail().y))) {
                ImGui::TableSetupScrollFreeze(0, 1);
                ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, 40.0f);
                ImGui::TableSetupColumn("File / Folder", ImGuiTableColumnFlags_WidthStretch, 2.2f);
                ImGui::TableSetupColumn("Size", ImGuiTableColumnFlags_WidthFixed, 90.0f);
                ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthFixed, 126.0f);
                ImGui::TableSetupColumn("Hash", ImGuiTableColumnFlags_WidthStretch, 1.1f);
                ImGui::TableSetupColumn("Details", ImGuiTableColumnFlags_WidthStretch, 1.2f);
                ImGui::TableHeadersRow();

                for (size_t i = 0; i < items_copy.size(); ++i) {
                    const auto& it = items_copy[i];

                    if (app.filter_idx == 1 &&
                        it.status != copy_commando::ItemStatus::Queued &&
                        it.status != copy_commando::ItemStatus::Copying &&
                        it.status != copy_commando::ItemStatus::Verifying) {
                        continue;
                    }
                    if (app.filter_idx == 2 &&
                        it.status != copy_commando::ItemStatus::Done &&
                        it.status != copy_commando::ItemStatus::Verified) {
                        continue;
                    }
                    if (app.filter_idx == 3 && !it.failed()) {
                        continue;
                    }
                    if (app.filter_idx == 4 && !it.skipped()) {
                        continue;
                    }

                    std::string name = it.source.filename().string();
                    if (name.empty()) name = it.source.string();
                    if (!search_q.empty() && to_lower_copy(name).find(search_q) == std::string::npos) {
                        continue;
                    }

                    ImGui::PushID(static_cast<int>(i));
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);
                    ImGui::TextDisabled("%zu", i + 1);

                    ImGui::TableSetColumnIndex(1);
                    std::string label = it.is_directory ? ("[DIR] " + name) : name;
                    ImGui::Selectable(label.c_str(), false, ImGuiSelectableFlags_SpanAllColumns);
                    if (ImGui::BeginPopupContextItem("RowCtx")) {
                        if (ImGui::MenuItem("Copy Source Path")) {
                            ImGui::SetClipboardText(it.source.string().c_str());
                        }
                        if (ImGui::MenuItem("Copy Destination Path")) {
                            ImGui::SetClipboardText(it.dest.string().c_str());
                        }
                        const std::string& hval = !it.dest_hash.empty() ? it.dest_hash : it.source_hash;
                        if (!hval.empty() && ImGui::MenuItem("Copy Hash")) {
                            ImGui::SetClipboardText(hval.c_str());
                        }
                        ImGui::Separator();
                        if (ImGui::MenuItem("Reveal Source in File Manager")) {
                            copy_commando::shell::reveal_in_file_manager(it.source);
                        }
                        if (ImGui::MenuItem("Reveal Destination in File Manager")) {
                            copy_commando::shell::reveal_in_file_manager(it.dest);
                        }
                        ImGui::EndPopup();
                    }
                    if (ImGui::IsItemHovered()) {
                        ImGui::SetTooltip("Src: %s\nDst: %s\n(Right-click for actions)",
                                          it.source.string().c_str(),
                                          it.dest.string().c_str());
                    }

                    ImGui::TableSetColumnIndex(2);
                    ImGui::TextUnformatted(it.is_directory ? "-" : format_bytes(it.size).c_str());

                    ImGui::TableSetColumnIndex(3);
                    if (it.status == copy_commando::ItemStatus::Copying ||
                        it.status == copy_commando::ItemStatus::Verifying) {
                        float item_frac = (it.size > 0)
                                              ? static_cast<float>(it.bytes_copied) / static_cast<float>(it.size)
                                              : 0.5f;
                        draw_led_progress_bar(item_frac,
                                              it.status == copy_commando::ItemStatus::Verifying,
                                              app.dark_theme);
                    } else {
                        draw_status_pill(it.status, app.dark_theme);
                    }

                    ImGui::TableSetColumnIndex(4);
                    const std::string& h = !it.dest_hash.empty() ? it.dest_hash : it.source_hash;
                    if (h.size() > 16) {
                        ImGui::Text("%s...", h.substr(0, 16).c_str());
                    } else {
                        ImGui::TextUnformatted(h.empty() ? "-" : h.c_str());
                    }

                    ImGui::TableSetColumnIndex(5);
                    ImGui::TextUnformatted(it.error.empty() ? "-" : it.error.c_str());
                    ImGui::PopID();
                }

                ImGui::EndTable();
            }
        }

        ImGui::End();

        ImGui::Render();
        int display_w = 0, display_h = 0;
        glfwGetFramebufferSize(window, &display_w, &display_h);
        glViewport(0, 0, display_w, display_h);
        if (app.dark_theme) {
            glClearColor(0.055f, 0.067f, 0.090f, 1.0f);
        } else {
            glClearColor(0.957f, 0.965f, 0.976f, 1.0f);
        }
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        glfwSwapBuffers(window);
    }

    if (app.engine && app.running.load()) {
        app.engine->cancel();
    }
    app.join_worker_if_needed();

    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();

    glfwDestroyWindow(window);
    NFD_Quit();
    glfwTerminate();
    copy_commando::shell::release_single_instance_lock();
    return 0;
}

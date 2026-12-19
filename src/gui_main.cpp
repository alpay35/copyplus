#include "copy_engine.h"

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
#include <filesystem>
#include <iomanip>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

constexpr const char* kAppTitle = "Copy Commando 2.0";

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

void apply_modern_theme(bool dark) {
    if (dark) {
        ImGui::StyleColorsDark();
    } else {
        ImGui::StyleColorsLight();
    }

    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = 8.0f;
    style.FrameRounding = 6.0f;
    style.ChildRounding = 6.0f;
    style.PopupRounding = 6.0f;
    style.ScrollbarRounding = 6.0f;
    style.GrabRounding = 6.0f;
    style.TabRounding = 6.0f;
    style.WindowPadding = ImVec2(14.0f, 12.0f);
    style.FramePadding = ImVec2(10.0f, 6.0f);
    style.ItemSpacing = ImVec2(8.0f, 7.0f);

    if (dark) {
        ImVec4* c = style.Colors;
        c[ImGuiCol_WindowBg] = ImVec4(0.10f, 0.11f, 0.14f, 1.00f);
        c[ImGuiCol_ChildBg] = ImVec4(0.13f, 0.15f, 0.19f, 1.00f);
        c[ImGuiCol_FrameBg] = ImVec4(0.17f, 0.19f, 0.24f, 1.00f);
        c[ImGuiCol_FrameBgHovered] = ImVec4(0.22f, 0.25f, 0.31f, 1.00f);
        c[ImGuiCol_FrameBgActive] = ImVec4(0.25f, 0.29f, 0.36f, 1.00f);
        c[ImGuiCol_Button] = ImVec4(0.20f, 0.24f, 0.31f, 1.00f);
        c[ImGuiCol_ButtonHovered] = ImVec4(0.26f, 0.32f, 0.42f, 1.00f);
        c[ImGuiCol_ButtonActive] = ImVec4(0.18f, 0.22f, 0.29f, 1.00f);
        c[ImGuiCol_Header] = ImVec4(0.19f, 0.23f, 0.30f, 1.00f);
        c[ImGuiCol_HeaderHovered] = ImVec4(0.24f, 0.30f, 0.40f, 1.00f);
        c[ImGuiCol_PlotHistogram] = ImVec4(0.23f, 0.57f, 0.96f, 1.00f);
        c[ImGuiCol_PlotLines] = ImVec4(0.27f, 0.78f, 0.56f, 1.00f);
        c[ImGuiCol_TableHeaderBg] = ImVec4(0.16f, 0.18f, 0.23f, 1.00f);
        c[ImGuiCol_TableRowBgAlt] = ImVec4(0.14f, 0.16f, 0.20f, 0.50f);
        c[ImGuiCol_Border] = ImVec4(0.22f, 0.25f, 0.31f, 0.75f);
    }
}

struct AppState {
    // User inputs
    std::vector<std::string> sources;
    char dest_buf[2048]{0};

    // Options
    int operation_idx{0};   // 0=Copy, 1=Move
    int verify_idx{1};      // 0=Off, 1=CRC32, 2=SHA-256
    int mode_idx{0};        // 0=Auto, 1=Sync, 2=Async
    int on_exist_idx{0};    // 0=Overwrite, 1=If Newer, 2=Skip, 3=Rename
    int buffer_idx{0};      // 0=64KB, 1=256KB, 2=1MB, 3=4MB
    bool dark_theme{true};
    bool show_queue{true};

    // Queue filter
    int filter_idx{0};      // 0=All, 1=Active, 2=Done, 3=Failed, 4=Skipped
    char search_buf[256]{0};

    // Engine & background worker
    std::shared_ptr<copy_commando::CopyEngine> engine;
    std::thread worker;
    std::atomic<bool> running{false};
    std::atomic<bool> has_run{false};

    // Thread-safe live progress & status
    std::mutex ui_mutex;
    copy_commando::ProgressSnapshot progress;
    copy_commando::CopyStats last_stats;
    std::string status_banner{"Ready — drag & drop files/folders or click Add"};
    std::string error_banner;

    // Throughput tracking
    std::chrono::steady_clock::time_point run_start;
    std::chrono::steady_clock::time_point last_sample_time;
    uint64_t last_sample_bytes{0};
    double current_mbps{0.0};
    std::array<float, 120> speed_history{};
    size_t speed_history_offset{0};

    // Cached items snapshot for table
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

        constexpr size_t kBufSizes[] = {64 * 1024, 256 * 1024, 1024 * 1024, 4 * 1024 * 1024};
        opt.buffer_size_bytes = kBufSizes[std::clamp(buffer_idx, 0, 3)];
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
        } else if (!engine) {
            return;
        }

        error_banner.clear();
        speed_history.fill(0.0f);
        speed_history_offset = 0;
        current_mbps = 0.0;
        last_sample_bytes = 0;
        run_start = std::chrono::steady_clock::now();
        last_sample_time = run_start;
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
    if (!g_app || g_app->running.load()) return;
    for (int i = 0; i < count; ++i) {
        if (paths[i]) {
            g_app->add_source_unique(paths[i]);
        }
    }
}

void glfw_error_callback(int error, const char* description) {
    std::fprintf(stderr, "GLFW Error %d: %s\n", error, description);
}

ImVec4 status_color(copy_commando::ItemStatus st, bool dark) {
    using namespace copy_commando;
    switch (st) {
        case ItemStatus::Done:
        case ItemStatus::Verified:
            return dark ? ImVec4(0.28f, 0.84f, 0.55f, 1.0f) : ImVec4(0.08f, 0.55f, 0.28f, 1.0f);
        case ItemStatus::Copying:
        case ItemStatus::Verifying:
            return dark ? ImVec4(0.32f, 0.68f, 1.00f, 1.0f) : ImVec4(0.10f, 0.42f, 0.82f, 1.0f);
        case ItemStatus::Skipped:
        case ItemStatus::Canceled:
            return dark ? ImVec4(0.95f, 0.74f, 0.28f, 1.0f) : ImVec4(0.75f, 0.48f, 0.05f, 1.0f);
        case ItemStatus::Failed:
        case ItemStatus::HashMismatch:
            return dark ? ImVec4(0.96f, 0.36f, 0.36f, 1.0f) : ImVec4(0.78f, 0.14f, 0.14f, 1.0f);
        case ItemStatus::Queued:
        default:
            return dark ? ImVec4(0.65f, 0.69f, 0.76f, 1.0f) : ImVec4(0.42f, 0.45f, 0.50f, 1.0f);
    }
}

} // namespace

int main(int argc, char* argv[]) {
    glfwSetErrorCallback(glfw_error_callback);
    if (!glfwInit()) {
        return 1;
    }

    NFD_Init();

#ifdef __APPLE__
    const char* glsl_version = "#version 150";
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 2);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE);
#else
    const char* glsl_version = "#version 130";
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 0);
#endif

    GLFWwindow* window = glfwCreateWindow(960, 720, kAppTitle, nullptr, nullptr);
    if (!window) {
        NFD_Quit();
        glfwTerminate();
        return 1;
    }
    glfwMakeContextCurrent(window);
    glfwSwapInterval(1);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.IniFilename = nullptr; // Keep workspace clean

    AppState app;
    g_app = &app;
    apply_modern_theme(app.dark_theme);

    // Optional CLI args pre-fill GUI sources/destination
    if (argc >= 2) {
        for (int i = 1; i < argc; ++i) {
            if (i + 1 == argc && argc >= 3) {
                std::strncpy(app.dest_buf, argv[i], sizeof(app.dest_buf) - 1);
            } else {
                app.add_source_unique(argv[i]);
            }
        }
    }

    glfwSetDropCallback(window, drop_callback);

    ImGui_ImplGlfw_InitForOpenGL(window, true);
    ImGui_ImplOpenGL3_Init(glsl_version);

    while (!glfwWindowShouldClose(window)) {
        glfwPollEvents();

        // Update throughput sample every 250ms while running
        auto now = std::chrono::steady_clock::now();
        if (app.running.load()) {
            double dt = std::chrono::duration<double>(now - app.last_sample_time).count();
            if (dt >= 0.25) {
                uint64_t cur_bytes = 0;
                {
                    std::lock_guard<std::mutex> lock(app.ui_mutex);
                    cur_bytes = app.progress.bytes_written;
                }
                double mbps = (cur_bytes >= app.last_sample_bytes)
                                  ? (static_cast<double>(cur_bytes - app.last_sample_bytes) / (1024.0 * 1024.0)) / dt
                                  : 0.0;
                app.current_mbps = mbps;
                app.last_sample_bytes = cur_bytes;
                app.last_sample_time = now;
                app.speed_history[app.speed_history_offset] = static_cast<float>(mbps);
                app.speed_history_offset = (app.speed_history_offset + 1) % app.speed_history.size();
            }

            // Refresh table snapshot periodically (every 200ms)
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

        ImGui::Begin("CopyCommandoMain", nullptr, root_flags);

        bool is_running = app.running.load();

        // === HEADER BAR ===
        ImGui::Text("COPY COMMANDO");
        ImGui::SameLine();
        ImGui::TextDisabled("v2.0  |  High-Speed File Transfer");
        ImGui::SameLine(ImGui::GetContentRegionAvail().x - 190.0f);
        if (ImGui::Button(app.show_queue ? "Compact View" : "Expanded View")) {
            app.show_queue = !app.show_queue;
        }
        ImGui::SameLine();
        if (ImGui::Button(app.dark_theme ? "Light" : "Dark")) {
            app.dark_theme = !app.dark_theme;
            apply_modern_theme(app.dark_theme);
        }
        ImGui::Separator();

        // === SOURCE & DESTINATION CARD ===
        ImGui::BeginDisabled(is_running);

        ImGui::Text("Sources (%zu)  ", app.sources.size());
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
        ImGui::TextDisabled("(or drag & drop files/folders anywhere)");

        ImGui::BeginChild("SourcesList", ImVec2(0, 74.0f), true);
        if (app.sources.empty()) {
            ImGui::TextDisabled("No sources added yet. Drag & drop files/folders here or use + Add Files / + Add Folder.");
        } else {
            int remove_idx = -1;
            for (int i = 0; i < static_cast<int>(app.sources.size()); ++i) {
                ImGui::PushID(i);
                if (ImGui::SmallButton("x")) {
                    remove_idx = i;
                }
                ImGui::SameLine();
                ImGui::TextUnformatted(app.sources[i].c_str());
                ImGui::PopID();
            }
            if (remove_idx >= 0) {
                app.sources.erase(app.sources.begin() + remove_idx);
            }
        }
        ImGui::EndChild();

        // Destination Row
        ImGui::AlignTextToFramePadding();
        ImGui::Text("Destination:");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 105.0f);
        ImGui::InputText("##dest", app.dest_buf, sizeof(app.dest_buf));
        ImGui::SameLine();
        if (ImGui::Button("Browse...", ImVec2(95.0f, 0.0f))) {
            nfdchar_t* out_path = nullptr;
            if (NFD_PickFolder(&out_path, nullptr) == NFD_OKAY && out_path) {
                std::strncpy(app.dest_buf, out_path, sizeof(app.dest_buf) - 1);
                NFD_FreePath(out_path);
            }
        }

        // Options Row
        const char* op_items[] = {"Copy", "Move"};
        const char* verify_items[] = {"Off", "CRC32", "SHA-256"};
        const char* mode_items[] = {"Auto", "Sync", "Async"};
        const char* exist_items[] = {"Overwrite", "If Newer", "Skip", "Rename"};
        const char* buf_items[] = {"64 KB", "256 KB", "1 MB", "4 MB"};

        ImGui::SetNextItemWidth(90.0f);
        ImGui::Combo("Action", &app.operation_idx, op_items, IM_ARRAYSIZE(op_items));
        ImGui::SameLine();
        ImGui::SetNextItemWidth(100.0f);
        ImGui::Combo("Verify", &app.verify_idx, verify_items, IM_ARRAYSIZE(verify_items));
        ImGui::SameLine();
        ImGui::SetNextItemWidth(90.0f);
        ImGui::Combo("Mode", &app.mode_idx, mode_items, IM_ARRAYSIZE(mode_items));
        ImGui::SameLine();
        ImGui::SetNextItemWidth(115.0f);
        ImGui::Combo("On Exist", &app.on_exist_idx, exist_items, IM_ARRAYSIZE(exist_items));
        ImGui::SameLine();
        ImGui::SetNextItemWidth(85.0f);
        ImGui::Combo("Buffer", &app.buffer_idx, buf_items, IM_ARRAYSIZE(buf_items));

        ImGui::EndDisabled();

        // === ACTION CONTROLS ===
        ImGui::Spacing();
        ImGui::BeginDisabled(is_running);
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.52f, 0.90f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.24f, 0.60f, 0.98f, 1.0f));
        if (ImGui::Button(app.operation_idx == 1 ? "Start Move" : "Start Copy", ImVec2(125.0f, 32.0f))) {
            app.start_transfer(false);
        }
        ImGui::PopStyleColor(2);
        ImGui::EndDisabled();

        ImGui::SameLine();
        bool can_pause = is_running && app.engine != nullptr;
        bool is_paused = can_pause && app.engine->is_paused();
        ImGui::BeginDisabled(!can_pause);
        if (ImGui::Button(is_paused ? "Resume" : "Pause", ImVec2(90.0f, 32.0f))) {
            if (is_paused) app.engine->resume();
            else app.engine->pause();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(90.0f, 32.0f))) {
            app.engine->cancel();
        }
        ImGui::EndDisabled();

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

        ImGui::SameLine();
        ImGui::BeginDisabled(is_running || !has_failed);
        if (ImGui::Button("Retry Failed", ImVec2(110.0f, 32.0f))) {
            app.start_transfer(true);
        }
        ImGui::EndDisabled();

        ImGui::SameLine();
        ImGui::BeginDisabled(is_running || !app.engine || !app.has_run.load());
        if (ImGui::Button("Export Log", ImVec2(105.0f, 32.0f))) {
            nfdchar_t* save_path = nullptr;
            nfdfilteritem_t filters[2] = {{"CSV Report", "csv"}, {"Text Report", "txt"}};
            if (NFD_SaveDialog(&save_path, filters, 2, nullptr, "copy-commando-report.csv") == NFD_OKAY && save_path) {
                std::string sp(save_path);
                bool is_csv = sp.size() >= 4 && sp.substr(sp.size() - 4) == ".csv";
                app.engine->export_report(sp, is_csv);
                NFD_FreePath(save_path);
            }
        }
        ImGui::EndDisabled();

        if (!err_msg.empty()) {
            ImGui::TextColored(ImVec4(0.96f, 0.36f, 0.36f, 1.0f), "Error: %s", err_msg.c_str());
        }

        // === LIVE PROGRESS & SPEED GRAPH CARD ===
        ImGui::Spacing();
        ImGui::BeginChild("ProgressCard", ImVec2(0, 145.0f), true);

        float file_frac = (prog.current_file_size > 0)
                              ? static_cast<float>(prog.current_file_bytes) / static_cast<float>(prog.current_file_size)
                              : (is_running ? 0.0f : (app.has_run.load() ? 1.0f : 0.0f));
        float total_frac = (prog.total_bytes > 0)
                               ? static_cast<float>(prog.bytes_written) / static_cast<float>(prog.total_bytes)
                               : (is_running ? 0.0f : (app.has_run.load() ? 1.0f : 0.0f));
        file_frac = std::clamp(file_frac, 0.0f, 1.0f);
        total_frac = std::clamp(total_frac, 0.0f, 1.0f);

        char file_overlay[256];
        if (!prog.current_file.empty() && is_running) {
            std::snprintf(file_overlay, sizeof(file_overlay), "File: %s (%.1f%%)",
                          prog.current_file.c_str(), file_frac * 100.0f);
        } else {
            std::snprintf(file_overlay, sizeof(file_overlay), "%s", banner.c_str());
        }

        char total_overlay[256];
        std::snprintf(total_overlay, sizeof(total_overlay), "Total: %.1f%%  (%s / %s)  |  %llu / %llu files",
                      total_frac * 100.0f,
                      format_bytes(prog.bytes_written).c_str(),
                      format_bytes(prog.total_bytes).c_str(),
                      static_cast<unsigned long long>(prog.files_done),
                      static_cast<unsigned long long>(prog.total_files));

        float left_w = ImGui::GetContentRegionAvail().x * 0.62f;
        ImGui::BeginGroup();
        ImGui::ProgressBar(file_frac, ImVec2(left_w, 24.0f), file_overlay);
        ImGui::ProgressBar(total_frac, ImVec2(left_w, 26.0f), total_overlay);

        double elapsed = app.has_run.load()
                             ? (is_running ? std::chrono::duration<double>(now - app.run_start).count()
                                           : (st.copy_ms + st.verify_ms) / 1000.0)
                             : 0.0;
        double avg_mbps = (elapsed > 0.05 && prog.bytes_written > 0)
                              ? (static_cast<double>(prog.bytes_written) / (1024.0 * 1024.0)) / elapsed
                              : 0.0;
        double display_mbps = is_running ? app.current_mbps : avg_mbps;
        double eta = (is_running && avg_mbps > 0.01 && prog.total_bytes > prog.bytes_written)
                         ? (static_cast<double>(prog.total_bytes - prog.bytes_written) / (1024.0 * 1024.0)) / avg_mbps
                         : 0.0;

        ImGui::Spacing();
        ImGui::Text("Speed: %.1f MB/s   |   Elapsed: %s   |   ETA: %s   |   Engine: %s",
                    display_mbps,
                    format_duration(elapsed).c_str(),
                    is_running ? format_duration(eta).c_str() : "00:00",
                    st.used_async ? "Async" : "Sync");
        ImGui::Text("Copied: %llu   Verified: %llu   Skipped: %llu   Failed: %llu",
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
                         ImVec2(ImGui::GetContentRegionAvail().x, 96.0f));
        ImGui::EndGroup();

        ImGui::EndChild();

        // === EXPANDED FILE QUEUE TABLE ===
        if (app.show_queue) {
            ImGui::Spacing();
            const char* filter_labels[] = {"All", "Active", "Done", "Failed", "Skipped"};
            for (int f = 0; f < 5; ++f) {
                if (f > 0) ImGui::SameLine();
                bool selected = (app.filter_idx == f);
                if (selected) {
                    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.52f, 0.90f, 1.0f));
                }
                if (ImGui::SmallButton(filter_labels[f])) {
                    app.filter_idx = f;
                }
                if (selected) {
                    ImGui::PopStyleColor();
                }
            }
            ImGui::SameLine();
            ImGui::SetNextItemWidth(220.0f);
            ImGui::InputTextWithHint("##search", "Search files...", app.search_buf, sizeof(app.search_buf));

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
                ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, 38.0f);
                ImGui::TableSetupColumn("File / Folder", ImGuiTableColumnFlags_WidthStretch, 2.2f);
                ImGui::TableSetupColumn("Size", ImGuiTableColumnFlags_WidthFixed, 85.0f);
                ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthFixed, 82.0f);
                ImGui::TableSetupColumn("Hash", ImGuiTableColumnFlags_WidthStretch, 1.1f);
                ImGui::TableSetupColumn("Details", ImGuiTableColumnFlags_WidthStretch, 1.2f);
                ImGui::TableHeadersRow();

                for (size_t i = 0; i < items_copy.size(); ++i) {
                    const auto& it = items_copy[i];

                    // Apply status filter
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

                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);
                    ImGui::Text("%zu", i + 1);

                    ImGui::TableSetColumnIndex(1);
                    if (it.is_directory) {
                        ImGui::Text("[DIR] %s", name.c_str());
                    } else {
                        ImGui::TextUnformatted(name.c_str());
                    }
                    if (ImGui::IsItemHovered()) {
                        ImGui::SetTooltip("Src: %s\nDst: %s",
                                          it.source.string().c_str(),
                                          it.dest.string().c_str());
                    }

                    ImGui::TableSetColumnIndex(2);
                    ImGui::TextUnformatted(it.is_directory ? "-" : format_bytes(it.size).c_str());

                    ImGui::TableSetColumnIndex(3);
                    ImGui::TextColored(status_color(it.status, app.dark_theme),
                                       "%s", copy_commando::item_status_label(it.status));

                    ImGui::TableSetColumnIndex(4);
                    const std::string& h = !it.dest_hash.empty() ? it.dest_hash : it.source_hash;
                    if (h.size() > 16) {
                        ImGui::Text("%s...", h.substr(0, 16).c_str());
                        if (ImGui::IsItemHovered()) {
                            ImGui::SetTooltip("Src: %s\nDst: %s",
                                              it.source_hash.c_str(), it.dest_hash.c_str());
                        }
                    } else {
                        ImGui::TextUnformatted(h.empty() ? "-" : h.c_str());
                    }

                    ImGui::TableSetColumnIndex(5);
                    ImGui::TextUnformatted(it.error.empty() ? "-" : it.error.c_str());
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
            glClearColor(0.10f, 0.11f, 0.14f, 1.0f);
        } else {
            glClearColor(0.94f, 0.94f, 0.96f, 1.0f);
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
    return 0;
}

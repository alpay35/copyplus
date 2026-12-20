#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace copy_commando {
namespace shell {

struct IntegrationResult {
    bool ok{false};
    std::string message;
};

// Returns the absolute path of the currently running executable.
std::filesystem::path current_executable_path();

// Checks whether OS right-click context menu entries are currently installed.
bool is_context_menu_installed();

// Installs right-click context menu entries for the current OS (user-level, no admin required):
//   - Windows: Explorer HKCU context menu (Files, Folders, Folder Background)
//   - macOS:   Finder Quick Actions (.workflow) in ~/Library/Services
//   - Linux:   Nautilus scripts, KDE Dolphin servicemenus, Nemo actions
IntegrationResult install_context_menu(const std::filesystem::path& gui_exe_path);

// Removes the installed OS right-click context menu entries.
IntegrationResult uninstall_context_menu();

// Opens the containing folder in Finder (macOS), Explorer (Windows), or xdg-open (Linux).
void reveal_in_file_manager(const std::filesystem::path& path);

// Simple user-local clipboard staging file for "Copy/Move with Copy Commando" -> "Paste here"
struct StagedTransfer {
    bool is_move{false};
    std::vector<std::string> sources;
};

bool save_staged_transfer(const StagedTransfer& staged);
StagedTransfer load_staged_transfer();

// Persistent MRU list of previous copy/move destination folders (up to 20 entries)
std::vector<std::string> load_recent_destinations();
std::vector<std::string> record_recent_destination(const std::string& dest, size_t max_entries = 20);
void clear_recent_destinations();

// Cross-platform single-instance coordination (prevents duplicate Dock/Taskbar icons)
struct InstanceCommand {
    std::string kind; // "copy", "move", "paste", "open"
    std::vector<std::string> paths;
};

// Attempts to become the primary GUI instance. Returns false if another instance is already running.
bool acquire_single_instance_lock();
void release_single_instance_lock();

// Sends launch arguments to the already-running primary instance.
bool send_command_to_running_instance(const InstanceCommand& cmd);

// Polls and consumes any pending commands sent by secondary launches.
std::vector<InstanceCommand> poll_instance_commands();

} // namespace shell
} // namespace copy_commando

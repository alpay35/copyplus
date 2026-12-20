#include "shell_integration.h"

#include <cstdlib>
#include <fstream>
#include <sstream>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#elif defined(__APPLE__)
#include <fcntl.h>
#include <mach-o/dyld.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#else
#include <fcntl.h>
#include <limits.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace copy_commando {
namespace shell {

namespace fs = std::filesystem;

namespace {

fs::path get_home_dir() {
#ifdef _WIN32
    const char* p = std::getenv("USERPROFILE");
    if (p && *p) return fs::path(p);
    return fs::temp_directory_path();
#else
    const char* p = std::getenv("HOME");
    if (p && *p) return fs::path(p);
    return fs::temp_directory_path();
#endif
}

fs::path staged_file_path() {
    return get_home_dir() / ".copyplus-staged.txt";
}

fs::path recent_destinations_path() {
    return get_home_dir() / ".copyplus-destinations.txt";
}

fs::path instance_lock_path() {
    return get_home_dir() / ".copyplus-instance.lock";
}

fs::path instance_inbox_path() {
    return get_home_dir() / ".copyplus-inbox.txt";
}

#ifdef _WIN32
HANDLE g_instance_mutex = nullptr;
#else
int g_instance_lock_fd = -1;
#endif

std::string shell_quote_posix(const std::string& s) {
    std::string out = "'";
    for (char c : s) {
        if (c == '\'') out += "'\\''";
        else out += c;
    }
    out += "'";
    return out;
}

#ifdef _WIN32
bool set_reg_sz(HKEY root, const std::wstring& subkey, const std::wstring& value_name, const std::wstring& data) {
    HKEY hkey = nullptr;
    if (RegCreateKeyExW(root, subkey.c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &hkey, nullptr) != ERROR_SUCCESS) {
        return false;
    }
    LONG res = RegSetValueExW(hkey,
                              value_name.empty() ? nullptr : value_name.c_str(),
                              0,
                              REG_SZ,
                              reinterpret_cast<const BYTE*>(data.c_str()),
                              static_cast<DWORD>((data.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(hkey);
    return res == ERROR_SUCCESS;
}

bool reg_key_exists(HKEY root, const std::wstring& subkey) {
    HKEY hkey = nullptr;
    if (RegOpenKeyExW(root, subkey.c_str(), 0, KEY_READ, &hkey) == ERROR_SUCCESS) {
        RegCloseKey(hkey);
        return true;
    }
    return false;
}

void delete_reg_tree(HKEY root, const std::wstring& subkey) {
    RegDeleteTreeW(root, subkey.c_str());
}
#endif

#ifdef __APPLE__
bool write_macos_workflow(const fs::path& services_dir,
                          const std::string& name,
                          const std::string& input_type,
                          const std::string& shell_script) {
    std::error_code ec;
    fs::path wf = services_dir / (name + ".workflow");
    fs::path contents = wf / "Contents";
    fs::create_directories(contents, ec);
    if (ec) return false;

    {
        std::ofstream plist(contents / "Info.plist");
        if (!plist) return false;
        plist << R"(<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
	<key>NSServices</key>
	<array>
		<dict>
			<key>NSMenuItem</key>
			<dict>
				<key>default</key>
				<string>)" << name << R"(</string>
			</dict>
			<key>NSMessage</key>
			<string>runWorkflowAsService</string>
			<key>NSRequiredContext</key>
			<dict>
				<key>NSApplicationIdentifier</key>
				<string>com.apple.finder</string>
			</dict>
			<key>NSSendFileTypes</key>
			<array>
				<string>)" << input_type << R"(</string>
			</array>
		</dict>
	</array>
</dict>
</plist>
)";
    }

    auto xml_escape = [](const std::string& s) {
        std::string out;
        for (char c : s) {
            if (c == '&') out += "&amp;";
            else if (c == '<') out += "&lt;";
            else if (c == '>') out += "&gt;";
            else out += c;
        }
        return out;
    };

    {
        std::ofstream wflow(contents / "document.wflow");
        if (!wflow) return false;
        wflow << R"(<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
	<key>AMApplicationBuild</key>
	<string>523</string>
	<key>AMApplicationVersion</key>
	<string>2.10</string>
	<key>AMDocumentVersion</key>
	<string>2</string>
	<key>actions</key>
	<array>
		<dict>
			<key>action</key>
			<dict>
				<key>AMAccepts</key>
				<dict>
					<key>Container</key>
					<string>List</string>
					<key>Optional</key>
					<true/>
					<key>Types</key>
					<array>
						<string>com.apple.cocoa.path</string>
					</array>
				</dict>
				<key>AMActionVersion</key>
				<string>2.0.3</string>
				<key>AMApplication</key>
				<array>
					<string>Automator</string>
				</array>
				<key>AMParameterProperties</key>
				<dict>
					<key>COMMAND_STRING</key>
					<dict/>
					<key>CheckedForUserDefaultShell</key>
					<dict/>
					<key>inputMethod</key>
					<dict/>
					<key>shell</key>
					<dict/>
					<key>source</key>
					<dict/>
				</dict>
				<key>AMProvides</key>
				<dict>
					<key>Container</key>
					<string>List</string>
					<key>Types</key>
					<array>
						<string>com.apple.cocoa.path</string>
					</array>
				</dict>
				<key>ActionBundlePath</key>
				<string>/System/Library/Automator/Run Shell Script.action</string>
				<key>ActionName</key>
				<string>Run Shell Script</string>
				<key>ActionParameters</key>
				<dict>
					<key>COMMAND_STRING</key>
					<string>)" << xml_escape(shell_script) << R"(</string>
					<key>CheckedForUserDefaultShell</key>
					<true/>
					<key>inputMethod</key>
					<integer>1</integer>
					<key>shell</key>
					<string>/bin/zsh</string>
					<key>source</key>
					<string></string>
				</dict>
				<key>BundleIdentifier</key>
				<string>com.apple.RunShellScript</string>
				<key>CFBundleVersion</key>
				<string>2.0.3</string>
				<key>CanShowSelectedItemsWhenRun</key>
				<false/>
				<key>CanShowWhenRun</key>
				<false/>
				<key>Category</key>
				<array>
					<string>AMCategoryUtilities</string>
				</array>
				<key>Class Name</key>
				<string>RunShellScriptAction</string>
				<key>InputUUID</key>
				<string>11111111-1111-1111-1111-111111111111</string>
				<key>Keywords</key>
				<array>
					<string>Shell</string>
					<string>Script</string>
				</array>
				<key>OutputUUID</key>
				<string>22222222-2222-2222-2222-222222222222</string>
				<key>UUID</key>
				<string>33333333-3333-3333-3333-333333333333</string>
				<key>UnlocalizedApplications</key>
				<array>
					<string>Automator</string>
				</array>
			</dict>
		</dict>
	</array>
	<key>connectors</key>
	<dict/>
	<key>workflowMetaData</key>
	<dict>
		<key>applicationBundleID</key>
		<string>com.apple.finder</string>
		<key>applicationBundleIDsByPath</key>
		<dict>
			<key>/System/Library/CoreServices/Finder.app</key>
			<string>com.apple.finder</string>
		</dict>
		<key>applicationPath</key>
		<string>/System/Library/CoreServices/Finder.app</string>
		<key>applicationPaths</key>
		<array>
			<string>/System/Library/CoreServices/Finder.app</string>
		</array>
		<key>inputTypeIdentifier</key>
		<string>com.apple.Automator.fileSystemObject</string>
		<key>outputTypeIdentifier</key>
		<string>com.apple.Automator.nothing</string>
		<key>presentationMode</key>
		<integer>15</integer>
		<key>processesInput</key>
		<integer>0</integer>
		<key>serviceApplicationBundleID</key>
		<string>com.apple.finder</string>
		<key>serviceApplicationPath</key>
		<string>/System/Library/CoreServices/Finder.app</string>
		<key>serviceInputTypeIdentifier</key>
		<string>com.apple.Automator.fileSystemObject</string>
		<key>serviceOutputTypeIdentifier</key>
		<string>com.apple.Automator.nothing</string>
		<key>serviceProcessesInput</key>
		<integer>0</integer>
		<key>workflowTypeIdentifier</key>
		<string>com.apple.Automator.servicesMenu</string>
	</dict>
</dict>
</plist>
)";
    }
    return true;
}
#endif

} // namespace

fs::path current_executable_path() {
#ifdef _WIN32
    wchar_t buf[MAX_PATH * 4]{};
    DWORD len = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
    if (len > 0) return fs::path(buf);
    return {};
#elif defined(__APPLE__)
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::string buf(size, '\0');
    if (_NSGetExecutablePath(buf.data(), &size) == 0) {
        std::error_code ec;
        return fs::canonical(fs::path(buf.c_str()), ec);
    }
    return {};
#else
    char buf[PATH_MAX]{};
    ssize_t len = ::readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (len > 0) {
        buf[len] = '\0';
        return fs::path(buf);
    }
    return {};
#endif
}

bool is_context_menu_installed() {
#ifdef _WIN32
    return reg_key_exists(HKEY_CURRENT_USER, L"Software\\Classes\\*\\shell\\CopyPlusCopy");
#elif defined(__APPLE__)
    std::error_code ec;
    fs::path svc = get_home_dir() / "Library" / "Services" / "Copy with CopyPlus.workflow";
    return fs::exists(svc, ec);
#else
    std::error_code ec;
    fs::path home = get_home_dir();
    return fs::exists(home / ".local/share/nautilus/scripts/Copy with CopyPlus", ec) ||
           fs::exists(home / ".local/share/kio/servicemenus/copyplus.desktop", ec) ||
           fs::exists(home / ".local/share/nemo/actions/copyplus-copy.nemo_action", ec);
#endif
}

IntegrationResult install_context_menu(const fs::path& gui_exe_path) {
    fs::path exe = gui_exe_path.empty() ? current_executable_path() : gui_exe_path;
    if (exe.empty()) {
        return {false, "Could not resolve executable path."};
    }

#ifdef _WIN32
    std::wstring exe_w = exe.wstring();
    std::wstring icon_w = L"\"" + exe_w + L"\",0";

    auto add_entry = [&](const std::wstring& base, const std::wstring& key,
                         const std::wstring& label, const std::wstring& args) -> bool {
        std::wstring full = base + L"\\" + key;
        if (!set_reg_sz(HKEY_CURRENT_USER, full, L"", label)) return false;
        set_reg_sz(HKEY_CURRENT_USER, full, L"Icon", icon_w);
        return set_reg_sz(HKEY_CURRENT_USER, full + L"\\command", L"",
                          L"\"" + exe_w + L"\" " + args);
    };

    bool ok = true;
    // Files
    ok &= add_entry(L"Software\\Classes\\*\\shell", L"CopyPlusCopy",
                    L"Copy with CopyPlus", L"--action copy \"%1\"");
    ok &= add_entry(L"Software\\Classes\\*\\shell", L"CopyPlusMove",
                    L"Move with CopyPlus", L"--action move \"%1\"");
    // Folders
    ok &= add_entry(L"Software\\Classes\\Directory\\shell", L"CopyPlusCopy",
                    L"Copy with CopyPlus", L"--action copy \"%1\"");
    ok &= add_entry(L"Software\\Classes\\Directory\\shell", L"CopyPlusMove",
                    L"Move with CopyPlus", L"--action move \"%1\"");
    ok &= add_entry(L"Software\\Classes\\Directory\\shell", L"CopyPlusPaste",
                    L"Paste here with CopyPlus", L"--paste \"%1\"");
    // Folder background
    ok &= add_entry(L"Software\\Classes\\Directory\\Background\\shell", L"CopyPlusPaste",
                    L"Paste here with CopyPlus", L"--paste \"%V\"");

    if (!ok) {
        return {false, "Failed to write Windows Registry context menu keys."};
    }
    return {true, "Windows Explorer right-click menu installed (Copy / Move / Paste)."};

#elif defined(__APPLE__)
    fs::path services_dir = get_home_dir() / "Library" / "Services";
    std::string exe_q = shell_quote_posix(exe.string());

    std::string copy_script = exe_q + " --action copy \"$@\" >/dev/null 2>&1 &\n";
    std::string move_script = exe_q + " --action move \"$@\" >/dev/null 2>&1 &\n";
    std::string paste_script = exe_q + " --paste \"$1\" >/dev/null 2>&1 &\n";

    bool ok = true;
    ok &= write_macos_workflow(services_dir, "Copy with CopyPlus", "public.item", copy_script);
    ok &= write_macos_workflow(services_dir, "Move with CopyPlus", "public.item", move_script);
    ok &= write_macos_workflow(services_dir, "Paste with CopyPlus", "public.folder", paste_script);

    if (!ok) {
        return {false, "Failed to create macOS Finder Quick Actions in ~/Library/Services."};
    }
    std::system("/System/Library/CoreServices/pbs -update >/dev/null 2>&1 &");
    return {true, "macOS Finder Quick Actions installed (Right-click -> Quick Actions / Services)."};

#else
    fs::path home = get_home_dir();
    std::error_code ec;
    std::string exe_q = shell_quote_posix(exe.string());

    // 1. GNOME / Nautilus scripts
    fs::path nautilus_dir = home / ".local/share/nautilus/scripts";
    fs::create_directories(nautilus_dir, ec);
    auto write_script = [&](const fs::path& p, const std::string& body) {
        std::ofstream f(p);
        if (f) {
            f << "#!/usr/bin/env bash\n" << body << "\n";
            f.close();
            ::chmod(p.c_str(), 0755);
        }
    };
    write_script(nautilus_dir / "Copy with CopyPlus",
                 exe_q + " --action copy \"$@\" >/dev/null 2>&1 &");
    write_script(nautilus_dir / "Move with CopyPlus",
                 exe_q + " --action move \"$@\" >/dev/null 2>&1 &");
    write_script(nautilus_dir / "Paste with CopyPlus",
                 exe_q + " --paste \"${1:-$PWD}\" >/dev/null 2>&1 &");

    // 2. KDE / Dolphin service menu
    fs::path kde_dir = home / ".local/share/kio/servicemenus";
    fs::create_directories(kde_dir, ec);
    {
        std::ofstream f(kde_dir / "copyplus.desktop");
        if (f) {
            f << "[Desktop Entry]\n"
              << "Type=Service\n"
              << "MimeType=all/all;\n"
              << "Actions=CopyPlusCopy;CopyPlusMove;CopyPlusPaste;\n"
              << "X-KDE-Submenu=CopyPlus\n\n"
              << "[Desktop Action CopyPlusCopy]\n"
              << "Name=Copy with CopyPlus\n"
              << "Icon=edit-copy\n"
              << "Exec=" << exe_q << " --action copy %F\n\n"
              << "[Desktop Action CopyPlusMove]\n"
              << "Name=Move with CopyPlus\n"
              << "Icon=edit-cut\n"
              << "Exec=" << exe_q << " --action move %F\n\n"
              << "[Desktop Action CopyPlusPaste]\n"
              << "Name=Paste here with CopyPlus\n"
              << "Icon=edit-paste\n"
              << "Exec=" << exe_q << " --paste %f\n";
        }
        ::chmod((kde_dir / "copyplus.desktop").c_str(), 0755);
    }

    // 3. Nemo actions
    fs::path nemo_dir = home / ".local/share/nemo/actions";
    fs::create_directories(nemo_dir, ec);
    auto write_nemo = [&](const std::string& fname, const std::string& title,
                          const std::string& args, const std::string& selection) {
        std::ofstream f(nemo_dir / fname);
        if (f) {
            f << "[Nemo Action]\n"
              << "Name=" << title << "\n"
              << "Exec=" << exe_q << " " << args << "\n"
              << "Selection=" << selection << "\n"
              << "Extensions=any;\n";
        }
    };
    write_nemo("copyplus-copy.nemo_action", "Copy with CopyPlus", "--action copy %F", "notnone");
    write_nemo("copyplus-move.nemo_action", "Move with CopyPlus", "--action move %F", "notnone");
    write_nemo("copyplus-paste.nemo_action", "Paste here with CopyPlus", "--paste %P", "any");

    return {true, "Linux context menus installed (Nautilus, Dolphin, Nemo)."};
#endif
}

IntegrationResult uninstall_context_menu() {
#ifdef _WIN32
    delete_reg_tree(HKEY_CURRENT_USER, L"Software\\Classes\\*\\shell\\CopyPlusCopy");
    delete_reg_tree(HKEY_CURRENT_USER, L"Software\\Classes\\*\\shell\\CopyPlusMove");
    delete_reg_tree(HKEY_CURRENT_USER, L"Software\\Classes\\Directory\\shell\\CopyPlusCopy");
    delete_reg_tree(HKEY_CURRENT_USER, L"Software\\Classes\\Directory\\shell\\CopyPlusMove");
    delete_reg_tree(HKEY_CURRENT_USER, L"Software\\Classes\\Directory\\shell\\CopyPlusPaste");
    delete_reg_tree(HKEY_CURRENT_USER, L"Software\\Classes\\Directory\\Background\\shell\\CopyPlusPaste");
    delete_reg_tree(HKEY_CURRENT_USER, L"Software\\Classes\\*\\shell\\CopyCommandoCopy");
    delete_reg_tree(HKEY_CURRENT_USER, L"Software\\Classes\\*\\shell\\CopyCommandoMove");
    delete_reg_tree(HKEY_CURRENT_USER, L"Software\\Classes\\Directory\\shell\\CopyCommandoCopy");
    delete_reg_tree(HKEY_CURRENT_USER, L"Software\\Classes\\Directory\\shell\\CopyCommandoMove");
    delete_reg_tree(HKEY_CURRENT_USER, L"Software\\Classes\\Directory\\shell\\CopyCommandoPaste");
    delete_reg_tree(HKEY_CURRENT_USER, L"Software\\Classes\\Directory\\Background\\shell\\CopyCommandoPaste");
    return {true, "Windows Explorer context menu removed."};
#elif defined(__APPLE__)
    std::error_code ec;
    fs::path services_dir = get_home_dir() / "Library" / "Services";
    fs::remove_all(services_dir / "Copy with CopyPlus.workflow", ec);
    fs::remove_all(services_dir / "Move with CopyPlus.workflow", ec);
    fs::remove_all(services_dir / "Paste with CopyPlus.workflow", ec);
    fs::remove_all(services_dir / "Copy with Copy Commando.workflow", ec);
    fs::remove_all(services_dir / "Move with Copy Commando.workflow", ec);
    fs::remove_all(services_dir / "Paste with Copy Commando.workflow", ec);
    std::system("/System/Library/CoreServices/pbs -update >/dev/null 2>&1 &");
    return {true, "macOS Finder Quick Actions removed."};
#else
    std::error_code ec;
    fs::path home = get_home_dir();
    fs::remove(home / ".local/share/nautilus/scripts/Copy with CopyPlus", ec);
    fs::remove(home / ".local/share/nautilus/scripts/Move with CopyPlus", ec);
    fs::remove(home / ".local/share/nautilus/scripts/Paste with CopyPlus", ec);
    fs::remove(home / ".local/share/kio/servicemenus/copyplus.desktop", ec);
    fs::remove(home / ".local/share/nemo/actions/copyplus-copy.nemo_action", ec);
    fs::remove(home / ".local/share/nemo/actions/copyplus-move.nemo_action", ec);
    fs::remove(home / ".local/share/nemo/actions/copyplus-paste.nemo_action", ec);
    fs::remove(home / ".local/share/nautilus/scripts/Copy with Copy Commando", ec);
    fs::remove(home / ".local/share/nautilus/scripts/Move with Copy Commando", ec);
    fs::remove(home / ".local/share/nautilus/scripts/Paste with Copy Commando", ec);
    fs::remove(home / ".local/share/kio/servicemenus/copy-commando.desktop", ec);
    fs::remove(home / ".local/share/nemo/actions/copy-commando-copy.nemo_action", ec);
    fs::remove(home / ".local/share/nemo/actions/copy-commando-move.nemo_action", ec);
    fs::remove(home / ".local/share/nemo/actions/copy-commando-paste.nemo_action", ec);
    return {true, "Linux context menus removed."};
#endif
}

void reveal_in_file_manager(const fs::path& path) {
    if (path.empty()) return;
#ifdef _WIN32
    std::wstring args = L"/select,\"" + path.wstring() + L"\"";
    ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
#elif defined(__APPLE__)
    std::string cmd = "open -R " + shell_quote_posix(path.string()) + " >/dev/null 2>&1 &";
    std::system(cmd.c_str());
#else
    std::error_code ec;
    fs::path target = fs::is_directory(path, ec) ? path : path.parent_path();
    std::string cmd = "xdg-open " + shell_quote_posix(target.string()) + " >/dev/null 2>&1 &";
    std::system(cmd.c_str());
#endif
}

bool save_staged_transfer(const StagedTransfer& staged) {
    std::ofstream out(staged_file_path());
    if (!out) return false;
    out << (staged.is_move ? "MOVE" : "COPY") << "\n";
    for (const auto& s : staged.sources) {
        out << s << "\n";
    }
    return true;
}

StagedTransfer load_staged_transfer() {
    StagedTransfer st;
    std::ifstream in(staged_file_path());
    if (!in) return st;
    std::string mode;
    if (!std::getline(in, mode)) return st;
    st.is_move = (mode == "MOVE");
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty()) st.sources.push_back(line);
    }
    return st;
}

std::vector<std::string> load_recent_destinations() {
    std::vector<std::string> list;
    std::ifstream in(recent_destinations_path());
    if (!in) return list;
    std::string line;
    while (std::getline(in, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) {
            line.pop_back();
        }
        if (!line.empty()) {
            list.push_back(line);
        }
    }
    return list;
}

std::vector<std::string> record_recent_destination(const std::string& dest, size_t max_entries) {
    auto list = load_recent_destinations();
    if (dest.empty()) return list;

    // Remove existing duplicate and insert at front (MRU)
    for (auto it = list.begin(); it != list.end(); ) {
        if (*it == dest) it = list.erase(it);
        else ++it;
    }
    list.insert(list.begin(), dest);
    if (list.size() > max_entries) {
        list.resize(max_entries);
    }

    std::ofstream out(recent_destinations_path());
    if (out) {
        for (const auto& item : list) {
            out << item << "\n";
        }
    }
    return list;
}

void clear_recent_destinations() {
    std::error_code ec;
    fs::remove(recent_destinations_path(), ec);
}

bool acquire_single_instance_lock() {
#ifdef _WIN32
    g_instance_mutex = CreateMutexW(nullptr, FALSE, L"Local\\CopyPlusSingleInstanceMutex_v2");
    if (!g_instance_mutex) {
        return true; // Fallback: allow launch if mutex creation fails
    }
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(g_instance_mutex);
        g_instance_mutex = nullptr;
        return false;
    }
    return true;
#else
    fs::path lp = instance_lock_path();
    g_instance_lock_fd = ::open(lp.c_str(), O_CREAT | O_RDWR, 0600);
    if (g_instance_lock_fd < 0) {
        return true;
    }
    if (::flock(g_instance_lock_fd, LOCK_EX | LOCK_NB) != 0) {
        ::close(g_instance_lock_fd);
        g_instance_lock_fd = -1;
        return false;
    }
    return true;
#endif
}

void release_single_instance_lock() {
#ifdef _WIN32
    if (g_instance_mutex) {
        CloseHandle(g_instance_mutex);
        g_instance_mutex = nullptr;
    }
#else
    if (g_instance_lock_fd >= 0) {
        ::flock(g_instance_lock_fd, LOCK_UN);
        ::close(g_instance_lock_fd);
        g_instance_lock_fd = -1;
    }
#endif
}

bool send_command_to_running_instance(const InstanceCommand& cmd) {
    std::ofstream out(instance_inbox_path(), std::ios::app);
    if (!out) return false;
    out << "BEGIN " << cmd.kind << "\n";
    for (const auto& p : cmd.paths) {
        out << "PATH " << p << "\n";
    }
    out << "END\n";
    out.flush();
    return true;
}

std::vector<InstanceCommand> poll_instance_commands() {
    std::vector<InstanceCommand> commands;
    fs::path inbox = instance_inbox_path();
    std::error_code ec;
    if (!fs::exists(inbox, ec) || fs::file_size(inbox, ec) == 0) {
        return commands;
    }

    // Atomically move inbox aside before reading so concurrent writers aren't lost
    fs::path processing = get_home_dir() / ".copyplus-inbox-read.txt";
    fs::rename(inbox, processing, ec);
    if (ec) {
        return commands;
    }

    std::ifstream in(processing);
    std::string line;
    InstanceCommand current;
    bool in_block = false;
    while (std::getline(in, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) {
            line.pop_back();
        }
        if (line.rfind("BEGIN ", 0) == 0) {
            current = InstanceCommand{};
            current.kind = line.substr(6);
            in_block = true;
        } else if (in_block && line.rfind("PATH ", 0) == 0) {
            current.paths.push_back(line.substr(5));
        } else if (in_block && line == "END") {
            commands.push_back(std::move(current));
            in_block = false;
        }
    }
    in.close();
    fs::remove(processing, ec);
    return commands;
}

} // namespace shell
} // namespace copy_commando

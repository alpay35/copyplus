# copy-commando

Fast, cross-platform **TeraCopy-style Desktop UI & CLI** file transfer utility written in C++17 for **Windows x64, macOS (arm64/x64/universal), and Linux x64**.

## Features
- **Modern TeraCopy-Style Desktop UI** (`copy-commando-gui.exe` / `Copy Commando.app` / `copy-commando-gui`):
  - **HiDPI / Retina Typography**: Native system sans-serif fonts (SF Pro on macOS, Segoe UI on Windows, Inter/Noto/DejaVu on Linux) with full Turkish & European UTF-8 support
  - **2026 Dark & Light Themes**: Obsidian/Indigo dark mode and Sonoma/Mica light mode with pill status badges
  - **All-OS Right-Click Context Menu Integration** (1-click `+ Context Menu` toggle in the header, or `--install-context-menu` / `--uninstall-context-menu`, no admin/root required):
    - **Windows Explorer**: `Copy with Copy Commando`, `Move with Copy Commando`, `Paste here with Copy Commando`
    - **macOS Finder**: Quick Actions / Services (`~/Library/Services/*.workflow`)
    - **Linux**: Nautilus scripts, KDE Dolphin ServiceMenus, and Nemo actions
  - **In-App Right-Click Context Menu**: Copy source/dest paths, copy hashes, or reveal items in Finder / Explorer / File Manager
  - **Drag & Drop** + native OS file/folder pickers
  - **Dual Progress Bars**, **Live Speed Graph (MB/s)**, ETA, **Pause / Resume / Cancel**, **Retry Failed**, filterable/searchable queue, **Compact / Expanded** view, and **CSV/TXT Report Export**
- **High-Performance Copy Engine**:
  - **Copy & Move** modes with automatic physical disk **Sync/Async** detection
  - Read-back integrity verification with **CRC32** (slicing-by-16) and **SHA-256**
  - Collision policies: `Overwrite`, `If Newer`, `Skip`, `Rename`
  - Metadata/timestamp preservation, Windows `\\?\` long paths (>260 chars), and disk preallocation

## Releases
Prebuilt Desktop UI + CLI packages for **Windows x64**, **macOS (arm64, x64, universal)**, and **Linux x64** are published under [GitHub Releases](https://github.com/alpay35/copy-commando/releases).

> **macOS note:** Because the `.app` bundle is ad-hoc signed, if macOS Gatekeeper warns on first launch, right-click `Copy Commando.app` → **Open** (or run `xattr -cr "Copy Commando.app"`).

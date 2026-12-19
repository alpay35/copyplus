# copy-commando

Fast, cross-platform **TeraCopy-style Desktop UI & CLI** file transfer utility written in C++17 (modernized and ported from the original 2016 Windows/WTL9 project by Manuel Saraiva).

## Features
- **TeraCopy-Style Desktop UI** (`copy-commando-gui.exe` on Windows / `Copy Commando.app` on macOS):
  - **Drag & Drop** files and folders directly onto the window
  - **Native OS File & Folder Pickers** (macOS `NSOpenPanel`, Windows `IFileDialog`)
  - **Dual Progress Bars** (current file + total transfer) and **Live Speed Graph (MB/s)** with ETA
  - **Pause / Resume / Cancel** live transfer controls
  - **Retry Failed** button to re-run only failed/mismatched/canceled items
  - **Filterable & Searchable File Queue Table** (All / Active / Done / Failed / Skipped) + **Compact / Expanded** view toggle
  - **Dark & Light Themes**
  - **Export Transfer Log** to `.csv` or `.txt`
- **High-Performance Copy Engine**:
  - **Copy & Move** modes (Move deletes source only after successful copy & optional hash verification)
  - **Automatic Sync/Async Decision** based on physical disk/volume detection (`Auto` / `Sync` / `Async`)
  - **Integrity Verification**: Slicing-by-16 **CRC32** and cryptographic **SHA-256** read-back verification
  - **Collision Policies**: `Overwrite`, `Overwrite if Newer`, `Skip`, `Rename`
  - **Metadata & Timestamp Preservation**, Windows `\\?\` long path (>260 chars) support, and filesystem preallocation

## CLI Usage

```bash
copy-commando [options] <source...> <destination>
```

### Options
- `-M, --move` — Move files instead of copying
- `-m, --mode <auto|sync|async>` — Copy mode (default: `auto`)
- `-v, --verify [crc32|sha256]` — Verify copied files (default: `crc32`)
- `-e, --on-exist <overwrite|newer|skip|rename>` — Collision policy (default: `overwrite`)
- `-b, --buffer <KB>` — Read/write buffer size in KB (default: `64`)
- `-r, --report <path>` — Export transfer report (`.csv` or `.txt`)
- `-q, --quiet` — Suppress progress output

## Building from Source

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release -DBUILD_GUI=ON
cmake --build build --config Release --parallel
```

## Releases
Prebuilt Desktop UI + CLI packages for **Windows x64** and **macOS (arm64, x64, universal)** are published under [GitHub Releases](https://github.com/alpay35/copy-commando/releases).

> **macOS note:** Because the `.app` bundle is ad-hoc signed, if macOS Gatekeeper warns on first launch, right-click `Copy Commando.app` → **Open** (or run `xattr -cr "Copy Commando.app"`).

---

### Original Project Notes
The original 2016 Visual Studio 2015 / WTL9 Windows-only source code is preserved under `file_copy/`.

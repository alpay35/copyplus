# copy-commando

Fast, cross-platform C++17 file copy utility (ported from the original Windows/WTL9 TeraCopy alternative by Manuel Saraiva).

## Features
- **Automatic sync/async copy decision** based on whether source and destination reside on the same physical disk/device (`--mode auto|sync|async`).
- **Slicing-by-16 CRC32 verification** (`--verify`) with read-back integrity check.
- **Metadata & timestamp preservation** (modification/access times, permissions on macOS/POSIX, Windows attributes & `\\?\` long paths >260 chars).
- **Collision handling** (`--on-exist overwrite|skip|rename`).
- **Preallocation** on supported filesystems to reduce fragmentation.

## Usage

```bash
copy-commando [options] <source> <destination>
```

### Options
- `-m, --mode <auto|sync|async>` — Copy mode (default: `auto`)
- `-v, --verify` — Verify copied files using CRC32
- `-e, --on-exist <overwrite|skip|rename>` — Collision policy (default: `overwrite`)
- `-b, --buffer <KB>` — Read/write buffer size in KB (default: `64`)
- `-q, --quiet` — Suppress progress output
- `-h, --help` — Show help message
- `--version` — Show version information

## Building from Source

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
```

## Releases
Prebuilt binaries for **Windows x64** and **macOS (arm64, x64, universal)** are automatically built via GitHub Actions and published under [GitHub Releases](https://github.com/alpay35/copy-commando/releases).

---

### Original Project Notes
The original 2016 Visual Studio 2015 / WTL9 Windows-only source code is preserved under `file_copy/`.

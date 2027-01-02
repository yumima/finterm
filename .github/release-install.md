Native C++20 financial intelligence terminal — Qt6, embedded Python analytics, 50+ screens.

### Downloads

| Platform | File | Notes |
|----------|------|-------|
| **Windows x64** | `finterm-*-setup.exe` | Run it: **Next**, **Finish** (per user, no administrator rights) |
| **Linux x64** | `finterm-*-linux-x64.AppImage` | `chmod +x` and run it, then **Install** (to `~/Applications`, with a menu entry) |
| **macOS** (Apple Silicon and Intel) | `finterm-*.dmg` | Open it, start finterm, then **Install** (to Applications, with a Dock tile) |

These builds are free and not code-signed (signing is a paid service), so the
first start asks once:
- **Windows** — "Windows protected your PC": *More info* → *Run anyway*.
- **macOS** — finterm is stopped the first time: *Done*, then System Settings →
  Privacy & Security → *Open Anyway* (macOS 13–14: right-click → *Open* → *Open* works too).
- **Linux** — the AppImage mounts itself with FUSE (`fusermount3`, part of Ubuntu 22.04+);
  without it, it still runs, unpacking itself each start (Ubuntu: `sudo apt install fuse3`).

The first start sets up finterm's own Python and libraries (about 8 GB, 10 GB free to start, 10–20 minutes, once).

**Already installed?** Run the new download the same way: it offers to update
the installed finterm and keeps your data (backed up first when its format
changes). On Windows an old copy in Program Files is replaced too.

### Requirements
- Windows 10/11 x64
- Ubuntu 22.04+ / Debian 12+ / Fedora 38+ (x86-64)
- macOS 13+ (Apple Silicon or Intel)

See the [README](https://github.com/hanlexon/finterm#install) for details.

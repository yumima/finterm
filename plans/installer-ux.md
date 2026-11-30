# Installer UX: the true issues, and the plan

Status: built (4.2.5). Phase 3's wizard was reworked 2026-11-30 — see the note under Phase 3, and
"As built" in `plans/installer-design.md`. Written as a plan, 2026-11-29, checked against main at 77b03ea8e (after 4.2.4). Follows the
4.2.3 installer (`plans/installer-design.md`). Each issue was checked in the code, in a
built artifact, or on a real machine. Items that still need a real machine are under
"To check".

Owner rules: free of charge, the simple and elegant solution, and technical choices decided
and explained in plain words.

## Decisions

- **macOS: one universal build** (Apple Silicon + Intel), and no thinning at install.
  - Intel Core i3/i5/i7/i9 and amd64 are one CPU type to macOS (`x86_64`). A universal
    app holds both versions of the code, and macOS runs the one that matches the Mac,
    with no step of ours. Apple ships its own apps this way.
  - The part that really depends on the chip is the Python setup (several GB). It is
    downloaded for the detected CPU only.
  - Thinning the installed app to one CPU was considered and dropped. It saves tens of
    MB beside GBs of Python, and it means re-signing the bundle on the user's Mac and a
    second way for the updater to go wrong. It would also make a drag-installed app
    differ from a clicked install.
  - Feasibility, checked:
    - Qt's macOS binaries are universal.
    - The five FetchContent libraries build from source, so they build for both.
    - There are no CPU intrinsics in `app/src`.
    - The only arm64-only native parts are Homebrew's OpenSSL, which is linked but never
      used (no `openssl/` include anywhere; Qt's TLS on macOS is Apple's), and the
      Homebrew Python.framework, which is never run. Both go.
    - The DMG stays about its current size (125 MB): the second CPU's code is offset by
      the framework that goes.
- **No licence click anywhere.** The AGPL sets rules for copying or changing the code,
  not for running it, so there is nothing for a user to accept. Linux and macOS already
  have no licence step; Windows drops its page. The licence stays in the install folder
  and in About.
- **No code signing.** finterm is free, and the user chooses whether to install. Apple's
  notarization costs $99/year. Windows' free route (SignPath) needs outside approval, and
  a new app still meets SmartScreen until it earns reputation. The one-time "Run anyway"
  / "Open Anyway" step is explained clearly instead.
- **Later, not now:** installing the ML packages on demand. Intel Macs stay testable while
  GitHub has `macos-15-intel`, its last Intel image.

## Issues (24)

Already fixed in 4.2.4 (690464410): the Windows Finished page has "Run finterm now".

### Blocking
1. **Intel Macs can't run finterm.** "You can't open the application because it is not
   supported on this Mac" on a Core i5, Ventura 13.7.8. `release.yml` builds
   `CMAKE_OSX_ARCHITECTURES=arm64` only.
2. **Windows: unticking a component breaks the app.** "Python Analytics Scripts" is an
   optional component (no `FORCED_INSTALLATION`) and holds `scripts/yfinance_data.py`:
   without it there is no data.

### macOS build
3. **Homebrew's OpenSSL is linked and bundled, and never used.** It is arm64-only.
4. **Homebrew's Python.framework is bundled, and never run.** PythonRunner uses the uv
   venvs. It is arm64-only, and the reason for the codesign workarounds (#139/#173/#191).

### First start (all systems)
5. **Packages are resolved live, per user.** 64 `>=` requirements in numpy2. An upstream
   release can break new installs between our releases.
6. **Linux downloads CUDA PyTorch**, 3.3 GB per venv, and nothing uses a GPU.
7. **Intel macOS: the last torch for Intel (2.2.2) is built for NumPy 1**, and the numpy2
   venv is NumPy 2.
8. **The self-test fetches one quote and imports none of the packages**, so 7 and its
   like pass CI.
9. **The uv cache is never pruned.** It's 23 GB on the dev machine.
10. **There's no free-space check, and the size isn't shown before a download of several GB.**
11. **"BEGIN SETUP" must be clicked after installing**, and the screen (3–5 min) and the
    docs (5–15) disagree.
12. **The CPU is read with `QSysInfo`**, which says x86_64 for an app forced under
    Rosetta. The Python setup would then fetch Intel packages on an Apple Silicon Mac.
13. **With no venv, PythonRunner runs `python3`/`python` from PATH.** On a Mac without the
    Command Line Tools that opens Apple's "install developer tools" dialog; on Windows,
    the Store alias.

### Windows
14. **The wizard has seven pages before Finish, an update included**: Welcome, Target,
    Components, License, Start Menu, Ready, Installing.
15. **An update forgets a custom folder.** The control script never sets `TargetDir` to
    the install it removes.
16. **The wizard is blocked while the old copy is removed.** `installer.execute` is
    synchronous, for up to about 60 s, with no progress text.

### Linux
17. **The FUSE advice is stale.** The runtime is `static-pie` (checked on the 4.2.0 file)
    and needs `fusermount3`, not libfuse2.
18. **The launch script mounts the image twice on every start** (about 80 lines of shell).
19. **The `.run` name hides that it's an AppImage** from AppImageLauncher, Gear Lever and
    file managers.
20. **The download is left in Downloads.** The design said the installer would offer to
    delete it.

### Linux and macOS
21. **The install dialog has up to four tick boxes and four buttons.** "Don't ask again"
    greys out Install, and "Start fresh" (already in Settings) sits beside the main button.
22. **Nothing shows between the dialog closing and the installed copy's window.**
23. **Uninstall.** There is none in the app on Linux and macOS (only `--uninstall`). On
    every system it keeps about 10 GB of rebuildable Python. Windows asks one
    all-or-nothing question.
24. **Docs.** They lead with right-click → Open, which macOS 15 removed. They say
    "Apple Silicon only" and give the stale libfuse2 advice.

## Plan

Each phase uses the usual loop (fix → build → test → commit), and the whole diff gets one
uncapped `/code-review` before the release.

### Phase 1: macOS for every Mac (1, 3, 4, 12)
- Build `-DCMAKE_OSX_ARCHITECTURES="arm64;x86_64"`. Stop linking OpenSSL on macOS, and
  remove the Python.framework embed with its symlink/codesign workarounds.
- CI gate: every Mach-O in the bundle has both `arm64` and `x86_64` (`lipo -archs`).
- Publish `finterm-<v>-macos-universal-setup.dmg`. The manifest lists it under both
  `macos-arm64` (existing installs' updaters) and `macos-x64`.
- Add a `macos-15-intel` job: the same DMG, `--install`, `--selftest` (plus phase 2's
  import check).
- One helper for the real CPU (`sysctl hw.optional.arm64`, true even under Rosetta), used
  by the Python setup, the updater and the install dialog. The dialog says "for Apple
  Silicon" or "for Intel".

### Phase 2: a reproducible, lighter first start (5–11, 13)
- Per-platform locks for each venv (linux-x64, windows-x64, macos-arm64,
  macos-x64): every package at one exact version, made by `tools/lock_python.py`
  and committed, with a ctest (`python_locks`) failing while one is older than
  its requirements file. Exact pins and no file hashes: a PyPI version's files
  can't be replaced once published, so the pins make installs reproducible,
  while hashes made the locks about 15× larger (4 MB per change). No compiled
  package is built on a user's computer: where a platform lacks a wheel for the
  newest version (Intel Mac: cryptography, scs, pymupdf…), the lock takes the
  newest one that has a wheel. Setup installs into the venvs from the lock and
  doesn't sync them, so packages the user added in Settings › Python Env stay.
- Linux torch from the CPU index, and xgboost-cpu (the default build pulls in
  NVIDIA's NCCL). Intel Mac: no torch, torchvision or stable-baselines3 in the
  numpy2 venv — with them it can't be resolved there at all (measured: Linux
  environments 10.8 GB → 7.9 GB, measured with a full --selftest).
- Self-test import check: **as built**, a fixed list of the compiled libraries finterm
  relies on, plus those a lock takes an older wheel of (`scripts/launch/import_check.py`).
  A library the lock has but that didn't install fails it. (Every top-level module of
  each lock would also import servers, notebooks and GUI toolkits, which have side
  effects.)
- `uv cache prune` after a successful setup. Free space checked first: 10 GB for a first
  setup (3.5 + 5.5 + 1: the measured 2.7 / 5.2 GB and room), less for what is missing;
  shown with the size ("about 8 GB, 10 GB free to start").
- Setup starts by itself. One time estimate, measured in CI, shared by the screen and
  the docs.
- With no venv: "setup needed", never PATH's Python.

### Phase 3: Windows wizard (2, 14, 15)
- Scripts go into the core component. One component, so no Components page.
- No License, Start Menu or Target pages. The wizard is Welcome → Ready (goes on by
  itself) → Installing → Finished ("Run finterm now" ticked).
- Reworked 2026-11-30: issue 16 was worse than written — the removal ran before the
  wizard was shown at all (IFW calls the page callback first). It now runs from the
  Installing page on IFW's thread, with progress text and no separate "busy" window. An update installs into the folder of the copy it removes.
  `TargetDir=` still works on the command line.
- Removal: **as built**, a small window of its own says "Removing the installed finterm
  from …" while it runs (a hidden PowerShell that closes once the removal's PowerShell
  has exited). IFW scripts have no timer or event loop (`installer.execute` waits with
  `waitForFinished`), so the wizard itself can't show progress. Under Constrained
  Language mode (AppLocker/WDAC) .NET is blocked and there is no window: the wizard is
  still for up to about a minute there.

### Phase 4: Linux and macOS assistant (18–22)
- The dialog has Install (Update / Open) · Run Without Installing · Quit, plus the Dock or
  favourites box on a first install, and Import when there's no data. "Don't ask again"
  and "Start fresh" are removed from it.
- "Starting finterm…" stays up until the installed copy reports its window, or 20 s.
- Offer to delete the download from `~/Downloads` (macOS already ejects the disk image).
- Launch script: **kept** (decided 2026-11-29 on a measurement). Its test mount
  answers in about 11 ms, so mounting twice costs about 20 ms a start. A static check
  (`/dev/fuse` and `fusermount`) can't tell a mount that will be refused (AppArmor,
  containers, a non-setuid fusermount), and then the start would fail, where the test
  mount falls back to unpacking.
- The Linux download is named `finterm-<v>-linux-x64.AppImage` (it was
  `-setup.run`). The in-app updater names its own download and old apps follow the
  manifest's URL, so one file is enough. The manifest and the download counts know
  both names.
- Run from Downloads, the downloaded file goes to the Trash once installed (the
  dialog says so; it can be restored from there).

### Phase 5: uninstall (23)
- About › **Uninstall finterm…** on Linux and macOS (the installed copy only). It asks
  two questions, both unticked: delete my data (every profile, saved keys), and remove
  the local AI engine (hearth: an app of its own that others may use; `hearth uninstall
  --yes`). Then it quits; the installed copy, started with `--uninstall --notify` once
  the window has gone, does the work and says what it did.
- Every uninstall removes the rebuildable folders (venv-numpy1/2, python, uv, uv-cache,
  models, runtime, updates; ~8 GB) and keeps the data: profiles, settings, market_data
  (hours to rebuild), backups. `--remove-data` removes those too: every saved key (all
  profiles, Start fresh's backups, the old identity), the data root, its backups and
  the settings.
- Windows: the uninstaller removes the same folders, except when an update removes the
  copy it replaces (`purge FintermUpdate=true`) or another install may use them. Its one
  question is "Also remove your data?", default No.

### Phase 6: docs (17, 24)
- README, site and design doc: every Mac, the macOS 15 "Open Anyway" path first, the
  Windows "Run anyway" step, FUSE (`fusermount3`), first-start size and time, and
  uninstall.

## To check on real machines
- The universal DMG on the Intel Ventura Mac from the report.
- Stock Ubuntu 24.04 GNOME Files: does a double-click start the AppImage after `chmod +x`?
- Windows: the wizard during removal, before and after phase 3 (CI GUI run screenshot).

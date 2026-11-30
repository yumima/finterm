# Handoff from the Windows session (2026-11-29/30)

All code below is on `main` as of `24438f492`; this file was added on top of it.
The earlier handoff (`HANDOFF-tv-stream.md`, on the Windows PC, not in the repo) is fully resolved.

## Open 1: Windows CI is not green — don't tag a release yet
- **Where it runs:** the release workflow, on branch `ci/windows-uninstall`. It's at `97462bedf`; push `main` there to re-run, which doesn't publish.
- **Reading failures without a sign-in:** CI failures now show up as **annotations**, which need no auth:
  `curl -s https://api.github.com/repos/yumima/finterm/check-runs/<job id>/annotations`
  (Job ids come from `/actions/runs/<run id>/jobs`.)
- **What fails:** only Windows **"Uninstall from the Apps list, finterm open"**. Every other job passed at `97462bedf`, including "Update a copy in a folder of its own", which passed from `098a1e355` on.
  - Annotation: `line 44: finterm was still open after the uninstall`.
  - Also: `[finterm] something runs from ...AppData\Local/finterm — its Python tools are kept`.
  - The uninstall waited its full 45 s.
- **Cause, part 1 (fixed in `24438f492`):** that step starts finterm as `--profile ci-uninstall`. Each profile is its own single instance with its own IPC key, and a bare `--quit` reaches only the default profile's. `closeFinterm` (controlscript.qs) now also sends `finterm --profile <p> --quit` for every profile in `profiles.json`.
- **Cause, part 2 (still open, the real blocker):** a **non-default profile's finterm receives the quit but does not exit.**
  - Measured here: `finterm --profile ci-uninstall`, 20 s after start, then a direct `finterm --profile ci-uninstall --quit`. The `--quit` exits 0, and the instance logs `Quitting: asked by another finterm (--quit)` (09:27:12). The process is still alive 15 s later.
  - The default profile's finterm does exit on `--quit` (sent 1, 3 or 8 s after start, every time).
  - So the bug is in finterm, not the installer. Something specific to a fresh/non-default profile keeps the process alive after `closeAllWindows()` + `quit()`. Candidates: a first-run or setup dialog's own loop, a window not covered by `closeAllWindows`, or a thread or child process holding the exit.
  - Its log: `%LOCALAPPDATA%\finterm\profiles\<p>\logs\finterm.log`.
  - Repro: start finterm with `--profile x`, wait 20 s, run `finterm --profile x --quit`, then check whether the first process exits.
  - On Linux too, probably: `--quit` is shared code. Worth checking there first.

## Open 2: Windows installer bug — a wizard install can vanish and install nothing
- **What the user saw** (2026-11-30, the CI-built `finterm-4.2.5-windows-x64-setup.exe` from run 46349960497, built at `c39fc0e85`):
  - The user double-clicked it. The wizard window disappeared, came back, disappeared again.
  - Then it was gone, with **nothing installed**: no install folder, no Apps entry, no crash in the event log, no leftover `.finterm-check`, no installer process.
  - No log exists for that run (IFW logs only with `--verbose`).
- **The same file, started again** (`setup.exe --verbose`, output captured), **installed fine.**
  - The log shows an **8 s gap** between "Loaded control script" (79 ms) and "Fetching latest update information" (8018 ms).
  - That's the welcome page, where `IntroductionPageCallback` runs the Apps-list lookup (`registeredInstalls`, PowerShell) while the wizard can't repaint. Likely connected to the vanishing window, but not proven.
- **Not reproduced on demand.** Next step: run the wizard repeatedly with `--verbose` captured until one run vanishes, then compare it with a good run.
- **The same installer predates `baeb0c3cb`**, so it also put the Start-menu shortcut at a relative `finterm\finterm.lnk` in the folder it was started from. This happened once inside the repo; I removed it. Current `main` fixes that shortcut.

### The flicker itself (same reports)
- **Reported by the user** with the CI-built installer: "it installs from beginning, but the install window disappears, then came back, then disappeared again, then came back — not user friendly at all."
- **Suspect:** the control script's PowerShell runs. Every `installer.execute` blocks the wizard (QProcess waitForFinished, no event loop), and `busyWindow()` opens a separate small PowerShell window during removals. The update path also runs several of them in a row: `removeInstall`, `closeFinterm`, the Apps-list lookup, `cmdOn` per folder. Each may steal focus or hide the wizard.
- **Not investigated.** Reproduce it with the wizard (the user's installer, or `cpack -G IFW` in a Release build with `%USERPROFILE%\fin\qtifw\Tools\QtInstallerFramework\4.7\bin` on PATH), watching which process owns the foreground window at each step.

## What changed today (Windows), with the root causes
1. **Windows N: video/sound without Media Foundation** — `67b5ed2e5`, review fixes `1469ca607`.
   - **Root cause:** Qt's `ffmpegmediaplugin.dll` hard-imports 5 MF functions (webcam only), so it can't load on N/KN. Its WASAPI sink then needs MF to resample.
   - **Fix:** `app/qt-plugins/ffmpeg/` relinks it from `Qt6FFmpegMediaPluginImpl.lib` with MF delay-loaded. It includes a patched `qffmpegaudiorenderer.cpp` (Qt 6.8.3, LGPL) that opens the sink in the device mix format.
   - **Packaging:** FFmpeg 7.1 headers are downloaded and SHA-256 pinned. CI copies the plugin back after windeployqt.
   - **Verified:** the CI-built installer plays video and audio on this Windows 11 Pro N PC.
2. **Crash on close** — `a5af07c3f`, `c1285a3c9`.
   - `AiChatBubble`'s event filter dereferenced the chat panel's scroll area while `panel_host_` was destroying it.
   - The panel pointers are now `QPointer`s, and service signals and timers use the panel as their context.
   - Before: 3 crashes in 7 closes. After: 0 in 10.
3. **Uninstall never ran its hooks** — `c39fc0e85`. This is the big one.
   - **Root cause:** IFW's maintenance tool loads the **control** script, never the component script, for GUI and `purge` alike. So closing finterm, the data question and the Python cleanup never ran on Windows.
   - **Fix:** all of it moved to `app/packaging/installer/config/controlscript.qs`, connected in `Controller()`.
   - Before this, IFW moved the running `finterm.exe` into `%TEMP%`. On the runner, `D:` and `C:` differ, so the move failed and the folder stayed.
4. **Uninstall's removals never worked** — `baeb0c3cb`.
   - `cmdOn` passed `rmdir "path"` as one argument. QProcess escapes the inner quotes as `\"`, which cmd rejects, and the error was hidden.
   - Now the path goes through `%FINTERM_P%` via PowerShell. The Windows test really runs it on four tricky folder names: 0/4 removed before, 4/4 after.
5. **Wizard Start-menu shortcut** — `baeb0c3cb`, `098a1e355`.
   - Hiding the start-menu page (`cc8a76ffe`, unreleased) left `@StartMenuDir@` as the bare relative name. A user saw "Error during installation process".
   - The controller now sets the full path. `release.yml` asserts the shortcut exists.
6. **Close finterm before uninstall** — `03a853421`.
   - A PowerShell helper named `From` is a reserved word in 5.1, so the script never parsed. It's renamed.
   - `finterm --quit` now retries until the quit is taken (it was lost during startup), and the uninstall waits 45 s by the clock.
   - The installer test parses every PowerShell script with 5.1's parser on Windows (83 now).
7. **Flaky `weekly_brief` test + a real bug** — `01be01901`.
   - The test waited for "any 5 steps" but asserted on specific ones.
   - `Progress.write` dropped states when the rename hit a reader-held file on Windows.
8. **Windows git hooks** — `091e0b3b3`, `0cfd63607`. Both hook scripts now use UTF-8; under cp1252 the README script emptied README and the personal-data guard crashed.
9. **CI** — `8a0fbe5fe`, `65c606311`, `97462bedf`.
   - New step "Uninstall from the Apps list, finterm open".
   - Copy-removal diagnostics.
   - Annotations on failure.

## Linux / macOS
- These don't use the IFW installer: they uninstall with `finterm --uninstall`, tested end to end in CI.
- Their only shared change is `--quit` (main.cpp: retry, act once). Both passed in CI at `c39fc0e85`.

## Tools for Windows work on this PC
- **Release build like CI's:** in `app/build-ci` (VS generator, Release, installer on). The commands are in `release.yml`.
- **Running CI steps locally:** `extract_step.py` (session scratchpad, not in the repo) writes a `release.yml` step's `run:` block out verbatim. Run it with `RUNNER_TEMP` on `D:` to match the runner, whose `D:` differs from `%TEMP%`'s `C:`.
- **Careful:** those steps use the real `LOCALAPPDATA`. To keep the user's data folder out of a test uninstall, set `LOCALAPPDATA` to a scratch folder for the uninstaller only. The data cleanup reads it; IFW's install folder does not.
- **Scratch left over:** `D:\fintest-rt` (the tool can't delete top-level drive folders). The user can delete it.

## Not done / known
- The 04:35 crash dump (4.2.4, `Qt6Core`, in `~QObjectPrivate`, near QProcess/network frames) wasn't diagnosed: there are no 4.2.4 symbols.
- The data-removal "Yes" path was not run for real. It goes through the fixed `cmdOn`, which is tested.
- Branches `ci/windows-n` and `ci/windows-uninstall` can be deleted once CI is green.
- This PC: the user may have the CI build installed; the user's Python tools were removed by a local test uninstall (finterm re-downloads them). User data intact; a backup is at `%USERPROFILE%/fin/finterm-data-backup-20261129`.

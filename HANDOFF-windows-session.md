# Handoff from the Windows session (2026-11-29/30)

All code below is on `main` as of `24438f492`; this file was added on top of it.
The earlier handoff (`HANDOFF-tv-stream.md`, on the Windows PC, not in the repo) is fully resolved.

## Open 1: Windows CI is not green — don't tag a release yet
- **Where it runs (changed 2026-11-30):** the release workflow, started by hand — `gh workflow run release.yml --ref main` — or by a release tag; never by an ordinary push. `.github/ci/run-results.sh main` shows every check and the installers to download. (Until then: a push to a `ci/…` branch.)
- **Reading failures without a sign-in:** CI failures now show up as **annotations**, which need no auth:
  `curl -s https://api.github.com/repos/yumima/finterm/check-runs/<job id>/annotations`
  (Job ids come from `/actions/runs/<run id>/jobs`.)
- **What fails:** only Windows **"Uninstall from the Apps list, finterm open"**. Every other job passed at `97462bedf`, including "Update a copy in a folder of its own", which passed from `098a1e355` on.
  - Annotation: `line 44: finterm was still open after the uninstall`.
  - Also: `[finterm] something runs from ...AppData\Local/finterm — its Python tools are kept`.
  - The uninstall waited its full 45 s.
- **Cause, part 1 (fixed in `24438f492`):** that step starts finterm as `--profile ci-uninstall`. Each profile is its own single instance with its own IPC key, and a bare `--quit` reaches only the default profile's. `closeFinterm` (controlscript.qs) now also sends `finterm --profile <p> --quit` for every profile in `profiles.json`.
- **Cause, part 2 (found and fixed 2026-11-30, Linux session, in the commit that edits this line):** not the profile — **a finterm in its Python setup.**
  - The step before ("Update over a Program Files copy") purges, which removes the Python tools; so the `ci-uninstall` finterm is in its first-run setup (as this PC was, after its test uninstall).
  - `--quit` is taken and the window closes, then `main()` returns into `~QCoreApplication`, which waits for Qt's global thread pool — where the setup's tasks wait on `uv pip install` for minutes. Stack (gdb, Linux repro): `QThreadPool::waitForDone` ← `~QCoreApplication` ← `main`. Closing the setup window and SIGTERM hang the same way.
  - Fix: `PythonSetupManager::stop()` on quit — the running command is ended, none starts, nothing unfinished is marked ready (the next start completes it). Linux repro: alive indefinitely before; exits in 0.3 s (`--quit`) / 0.2 s (SIGTERM) after, no `uv` left running.

## Open 2: Windows installer bug — a wizard install can vanish and install nothing
- **The flicker's cause (found 2026-11-30 in IFW 4.8.1's source; reworked in `baf5fd141`, first run on Windows in CI run 46493141988):**
  IFW calls the introduction page's callback **before it shows the wizard** (`TabController::init`: `restart()`, then `setVisible()`).
  The lookup (the 8 s), the update question, the whole removal and its busy window all ran with no installer window on screen.
  A refusal's `gui.rejectWithoutPrompt()` closed a wizard that IFW showed right after. Now the Welcome page shows at once and the
  work runs from the Installing page on IFW's thread; see `controlscript.qs`'s header.
- **Still not explained: the run that installed nothing.** To check on that PC: Defender's Protection history at that time (the old
  busy window was a hidden PowerShell with an encoded command — what security software stops), and Event Viewer for an
  Application Hang (1002). And by hand, since CI can't: click **Cancel** while the wizard says "Removing the installed finterm…",
  and start the installer by double-click (CI always passes `--verbose`, which skips IFW's console detach).
- **What the user saw** (2026-11-30, the CI-built `finterm-4.2.5-windows-x64-setup.exe` from run 46349960497, built at `c39fc0e85`):
  - The user double-clicked it. The wizard window disappeared, came back, disappeared again.
  - Then it was gone, with **nothing installed**: no install folder, no Apps entry, no crash in the event log, no leftover `.finterm-check`, no installer process.
  - No log exists for that run (IFW logs only with `--verbose`).
- **The same file, started again** (`setup.exe --verbose`, output captured), **installed fine.**
  - The log shows an **8 s gap** between "Loaded control script" (79 ms) and "Fetching latest update information" (8018 ms).
  - That's the welcome page, where `IntroductionPageCallback` runs the Apps-list lookup (`registeredInstalls`, PowerShell) while the wizard can't repaint. Likely connected to the vanishing window, but not proven.
- **Not reproduced on demand.** Next step: run the wizard repeatedly with `--verbose` captured until one run vanishes, then compare it with a good run.
- **Leads (Linux session, 2026-11-30 — none proven):**
  - The 8 s Welcome-page block is over Windows' 5 s hung-window limit: Windows hides the window behind a "Not Responding" ghost and swaps it back when it answers — what "disappeared, came back" looks like. Look in Event Viewer › Application for **Application Hang (event 1002)** entries for the installer at that time (a crash, 1000, was looked for; a hang was not). Closing a ghost ends the process with only a 1002.
  - That build had the relative `@StartMenuDir@` shortcut: it resolves against the folder the installer was started from, so a double-click and a terminal run can differ.
  - A finterm left alive by Open 1 (setup running, window gone) keeps its install folder "in use" — fixed now.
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

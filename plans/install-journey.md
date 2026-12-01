# The install journey: what a user goes through, and what proves it

Status: draft for the owner's approval, 2026-11-30. Describes what finterm does **today** (after
commits up to 5df1db091) from download to uninstall, per system, and lists the decisions to take
before anything more is built. Companion to `plans/installer-redesign.md` (the mechanism and the
release); this is the user's side.

How to read it:
- **[seen]** watched happen (a run, a probe, a CI step). **[code]** read in the code, not watched.
  **[?]** not known.
- **Proof**: the automated check that would fail if the step broke — or **person** (the checklist
  in `installer-redesign.md`) — or **none**.

The rule underneath all of it: **one finterm per profile**; a second start opens a window in the
running one. Different profiles run side by side. [seen: holds across start names and start
folders since 777980837 / 5df1db091 on Linux; macOS and Windows not yet run with them.]

## 1. Get it and start it

| | Windows | macOS | Linux |
|---|---|---|---|
| Download | `finterm-<v>-windows-x64-setup.exe` (169 MB [seen]) | `…-macos-universal-setup.dmg` (80 MB [seen]) | `…-linux-x64.AppImage` (66 MB [seen]) |
| The system's warning (unsigned) | SmartScreen: More info → Run anyway [code: README] | right-click → Open → Open [code: README] | `chmod +x`, run [code: README] |
| What starts | the installer wizard | finterm from the disk image, which offers to install | finterm, which offers to install |
| Proof | none (a person) | none (a person) | none (a person) |

## 2. Install

| | Windows | macOS / Linux |
|---|---|---|
| What the user sees | Welcome → (Ready, goes on by itself) → Installing, with a line saying what it is doing → Finished, "Run finterm now" [code + CI green; **not yet watched on a screen**] | one dialog: Install / not now; then finterm restarts from its installed place [code] |
| Where it goes | `%LOCALAPPDATA%\Programs\finterm`, no administrator [seen: CI] | `/Applications` or `~/Applications`; `~/Applications/finterm.AppImage` + menu entry + `finterm` command [seen: CI, Linux] |
| Over an installed copy | removed by its own uninstaller, data kept; never from a newer version down [code; update path seen in CI, downgrade refusal only in the script test] | replaced in one step, previous version kept beside it; a newer one is not replaced [seen: unit test, Linux] |
| A finterm is open | asked to quit (4.2.5 on), else its windows closed; still open → Retry / Cancel [code] | the install offer is for a copy that is not the running one [code] |
| It refuses | one error box with the reason, nothing changed, `%TEMP%\finterm-setup.log` [code] | the dialog says why [code] |
| No display (SSH) | not applicable | **fails**: the AppImage has only the X11 display plugin [seen] — `--install` needs a display |
| Proof | CI: default install, update over a copy (wizard and unattended), Program Files copy | CI: install, same-version reinstall; unit tests (Linux only) |
| Gaps | how it looks; Cancel mid-way; started by double-click (CI passes `--verbose`) | macOS has no unit test; CI's command-line runs borrow the build machine's display plugin [seen] |

## 3. First start: the Python tools (the longest part of installing)

The same on all three systems. [code unless marked]

| Step | What the user sees today |
|---|---|
| Before any window | a status check on the main thread; after an interrupted setup it can take up to ~3 minutes with nothing on screen [code — to confirm] |
| The setup window | "finterm downloads its own Python tools and data libraries once: about 8 GB of disk (10 GB free to start), 10–20 minutes, an internet connection." Starts by itself. |
| Progress | five rows. The bars are a timer (0→85 in ~8 s, then held) — not progress. Elapsed time, and the **whole computer's** network speed. No bytes, no estimate. |
| Meanwhile | finterm is not usable. After **15 minutes** a "taking longer than expected — SKIP & CONTINUE" button appears — inside the stated 10–20 minutes (measured once: 17.5 min, 7.9 GB, Linux [code comment]). |
| Done | "Everything is ready! Launching finterm…", the main window, then account and PIN. |
| Quit or close mid-way | it stops within a second; the next start goes on from what is there [seen, Linux] |

What can go wrong, and what the user is told today [code — none of these has been watched]:

| Case | Today |
|---|---|
| Less than 10 GB free | said before anything is downloaded, with the numbers. On a resumed setup only 1 GB is asked for. |
| No network at the start | "Setup stopped: … Check your internet connection and try again." + RETRY |
| Network or disk fails **during** the package install | ends as success: "Could not install a, b, c … will try again at the next start. Launching…" |
| A package that can never install | the setup window again at **every** start, then the same message |
| A corrupt download of the installer tool | "check your internet connection" (the real reason is only in the log) |
| The first check and the screen's check disagree | "ALREADY COMPLETE", a disabled button, no way forward |

Proof: CI's self-test installs everything headless and imports every library, on all three systems
(it never shows the window). Since 2026-11-30 `app/tests/setup/test_first_run.sh` runs the program
itself with stand-in tools through three failure cases (Linux job; also by hand, in seconds): seen
to fail on the code before the fixes below, and to pass after. Still unproven: the stated time and
size per system, and a resume after a quit mid-way (seen once by hand, Linux).

**Changed 2026-11-30 (decisions 1–5 below, each reproduced first):** the bars no longer run on a
timer or sit at "5%" — a step at work shows a moving bar, real figures where there are some; "taking
longer than expected" comes at 30 minutes, not 15; when the packages cannot be installed setup
**fails**, with the tool's reason and Retry, instead of "done" and an empty finterm; a few packages
that will not install are retried behind the open finterm instead of the setup screen at every
start; "ALREADY COMPLETE" opens finterm; and the screen's texts are no longer cut off.
The table above describes it before those changes.

## 4. Use: one finterm per profile

| | Today |
|---|---|
| Start it again | a new window in the running finterm [code] |
| Another profile | its own finterm, side by side [code] |
| Switch profile in Settings | starts the other profile and quits this one. On an AppImage it starts the program **inside the mount of the one that is quitting** [code — whether it survives: ?] |
| Two finterms from one AppImage where FUSE is missing | share one unpack folder [code: the launch script]; whether the first to exit removes it under the other: [?] |
| Proof | CI: uninstall with a finterm open in another profile (the check that found both identity faults) |

## 5. Update

[code unless marked — the updater's own code has **no automated test**; CI tests only the helper
script it starts, with hand-made inputs]

| | Today |
|---|---|
| When | on request (Help / About › Check for Updates), or daily with "Auto update" on: a new install has it on unless the first-time setup screen's box is unticked (since 2026-11-30); an install set up earlier is asked in the status bar until answered |
| What | Windows: a zip; macOS: the disk image; Linux: the AppImage — from the GitHub release, its SHA-256 from `updates.json` on `main` (HTTPS; no signature) |
| Verified | hashed while it downloads and again on disk; installed only if both agree with the manifest |
| Applied | "Restart now", or when finterm quits. Not when the quit came from an installer, an uninstall or a profile switch. |
| During | no window. Starting finterm meanwhile: Windows/macOS say "being updated, start it again in a moment"; Linux just starts. |
| After | status bar "UPDATED TO vX ✓", or "UPDATE PROBLEM — DETAILS" with the reason |
| The new version cannot start | the third start that never reached 5 s of main window puts the previous version back, with the data as it was; that release is not installed by itself again |
| Cannot update in place (no write access, a development build) | downloads the installer and starts it; no word on why |
| Never | down to an older version [seen: unit test] |

Proof since 2026-11-30: `app/tests/updater/test_boot_count.sh` runs the program itself (Linux job, and
by hand) through the put-back rule — two starts that die are counted, the third restores and starts
the previous version and reports it; a version that comes up is confirmed; another profile's update
and an update that never happened are left alone. Seen to fail with the count and the confirmation
each broken on purpose. **Still without a test:** check → download → verify → stage. It runs only in
a release build against the real manifest address, and making that address overridable for a test
would be a way to redirect updates; it stays read-in-code until there is a safer way.

Known thin spots [code — to confirm]: a crash before the start is counted never triggers the
put-back; killed twice within 5 s of starting, a good version is put back; a version released again
under the same number leaves the manifest with the old hash until the release's last job has run;
CI never updates from the previous release to the new build on Linux or macOS.

## 6. Uninstall

| | Windows | macOS / Linux |
|---|---|---|
| Where | Settings › Apps › finterm › Uninstall, or About › "Uninstall finterm…" — both start `finterm.exe --uninstall --ask` (since 2026-11-30; see below) | About › "Uninstall finterm…", or `finterm --uninstall` |
| Asked first | the same dialog as macOS / Linux: a tick box for the data, off by default | a tick box for the data (and for the local AI engine), off by default |
| Then | every finterm closed, in every profile; the program, its shortcuts, the Apps entry, the Python tools (about 8 GB) removed | the same: program, menu entry / Dock tile, command, the Python tools, what an interrupted update left |
| Data | kept unless Yes; then the data folder with every profile, its backups, settings, saved keys | the same |
| It cannot finish | a finterm that will not close, or a restricted PowerShell: refused, with the reason, nothing removed; the folder in use: the program stays whole, said; otherwise a message naming what stayed | a message naming what stayed |
| Another install shares the data | everything kept, and said when that cannot be ruled out | not applicable |
| Proof | CI: uninstall from the Apps list with a finterm open [seen green] | CI: uninstall with a finterm open [seen failing — the two identity faults; fixed, awaiting CI]; unit tests (Linux) |
| Gaps | the wizard's uninstall window (CI uses the command line); data removal on Yes | data removal on Yes; macOS |

**Windows, changed 2026-11-30 (written; first tried by the next run).** The cause: the wizard's
maintenance tool is not part of a version — the in-place update helper copies the installed one into
the new version's folder [code, 4.2.4 and now], so a 4.2.4 install updated in place kept 4.2.4's
uninstaller for good. Now the uninstall is finterm's own on Windows as elsewhere
(`core/setup/WindowsInstall.h`): the installed finterm names itself as the Apps entry's uninstaller at
its start (a version the updater puts back gets the wizard's tool named again), asks with the same dialog, closes
every finterm, removes the Python tools and — when ticked — the data; the program folder, its
shortcuts and its Apps entry go once it has exited (`remove-program.ps1`: the folder is renamed
first, so all of the program goes or none). The wizard's tool stays for the wizard's own replace step
and for an install whose finterm has never started. Proof: the two Windows uninstall checks in
`release.yml` (the second installs the published release, updates it with that release's own helper,
and uninstalls). Not seen on a screen yet.

## 7. Decisions for the owner

Each has my recommendation; none is built. "Confirm first" means: reproduce it before changing it.

| # | Decision | Recommendation |
|---|---|---|
| 1 | First-run progress shows a timer, not progress | Confirm first, then show what is true: the step, what is being fetched, and real counts where the tools give them. A bar that lies is worse than none. **Done** 603ab7048 (seen before and after). |
| 2 | "Taking longer than expected" at 15 min, inside "10–20 minutes" | One of the two is wrong. Move the prompt past the stated range (e.g. 30 min), or state the range from measured times per system. **Done** 603ab7048: 30 min (read in code, not waited for). |
| 3 | Package-install failures end as "success, some missing" | Confirm first. Then: a failure of the network or the disk is said as that, with Retry; only a single package that cannot install is "missing". **Done** c9b9cbed2 (seen before and after). |
| 4 | Setup window at every start when one package cannot install | Confirm first. Then: retry it in the background (the status-bar path that exists), not the full window. **Done** 846a48fcd (seen before and after). |
| 5 | "ALREADY COMPLETE" dead end | Confirm first; if real, that state goes straight to the main window. **Done** 5967976e8 (seen before and after). |
| 6 | Linux: no install without a display | Ship the `offscreen` display plugin in the AppImage and make CI stop borrowing the build machine's. Small; needed for the checks to be hermetic anyway. **Written** 4a0fb56dd — not yet built by CI. |
| 7 | Linux: profile switch starts the program inside the quitting mount; two unpack-mode instances share a folder | Confirm both first (each is one experiment with the shipped AppImage). |
| 8 | The updater's own code has no test | Before any change to it: tests for download-verify-stage and for the start count / put-back, driven with a local manifest. This is the largest untested part of the journey. **Half done** (this commit): the start count / put-back has its check. Download-verify-stage has none yet (see section 5). |
| 9 | Update when in place is impossible gives no reason | Say why ("finterm cannot write to …"), then offer the installer. |
| 10 | Windows wizard → self-install | As in `installer-redesign.md` step 3: a trial first. |
| 11 | A screenshot of every installer and setup screen, per system, saved by each CI run | Try it on one system first; if it works, the owner reviews the real screens in minutes without installing. **Linux done** (this commit): `app/tests/screens/capture_screens.sh` — six pictures, an artifact of each run (`finterm-screens-linux`); five seen locally, the install offer only a release build shows. Windows: written (`.github/ci/win-pictures.ps1`: the wizard started as a double-click starts it, recorded twice a second through to finterm's first start, artifact `finterm-screens-windows`) — **not run yet**: it cannot be tried off Windows. macOS: not yet. |

## 8. What "done" means for a release

1. Every row above has a proof, or is on the person's checklist, or is listed here as an accepted gap.
2. One run green on all jobs.
3. The checklist done by a person on Windows and Linux (macOS when a Mac is at hand).

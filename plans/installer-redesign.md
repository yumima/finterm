# Install, update, uninstall and release: assessment and plan

Status: approved in direction by the owner 2026-11-30 ("go"); reviewed again the same day for
correct / clean / complete / consistent. Step 1 is under way; nothing in steps 2–4 is built.
Every factual statement is marked **[measured]** (seen happen), **[source]** (read in code, not seen
happen) or **[judgement]**. A step is done only when its "Done when" has been observed.

## Verdict

| Part | Verdict | Why |
|---|---|---|
| Linux / macOS install, uninstall | Sound | finterm installs itself, in C++, with unit tests. |
| In-place update (all three) | Sound | One helper per system, atomic swap, rollback; tested end to end. |
| Windows install / uninstall | Wrong shape | A second mechanism (Qt IFW + script + PowerShell) beside the one that works. |
| The checks of the installers | Wrong shape | Inline in CI, not runnable locally, lean on the build machine, read logs. |
| Release | Two changes needed | Rebuilds on the tag; Linux/macOS artifacts waited for the checks. |

## Evidence

1. **The defects follow the second mechanism.** [source: the Windows handoff list, this week's
   commits] The installer-specific defects sit in the IFW path: uninstall hooks that never ran,
   `rmdir` that never removed, a reserved word that stopped a script, the relative Start-menu path,
   the wizard working before it was visible, refusals that did not close it. (The quit hang was in
   the app itself, on every system.)
2. **The Windows script cannot be tested as written.** [source] Our test replaces IFW with stand-ins
   we wrote; twice they said what we believed, not what IFW does.
3. **Windows has two of everything.** [source] Two ways to update, and the in-app updater carries the
   wizard's maintenance tool forward unchanged.
4. **The checks are not hermetic.** [measured] The shipped AppImage has only the `xcb` display plugin;
   CI's command-line checks pass because the build machine's Qt supplies `offscreen`. Every wizard
   run in CI passes `--verbose`, which a user never does.
5. **The checks are code nobody can run.** [measured] ~1,900 lines of inline shell. Two checks written
   2026-11-30 were wrong (a process name; a `TMPDIR`), each found by an hour-long run.
6. **One long chain.** [measured] Each Windows check runs on what the one before left.
7. **A person waited for everything.** [measured] Linux and macOS uploaded their installer after their
   checks; the tag builds again after a branch passed (31–40 min).
8. **A scratch home does not isolate a check.** [measured, 2026-11-30] "Is finterm already running"
   is decided by program path + user + profile. A default-profile check run from the build folder
   was a second instance of the owner's live finterm and sent it a quit request (not taken).

9. **An update did not update the uninstaller.** [source, 2026-11-30] The Windows update helper copies
   the installed maintenance tool into the new version (4.2.4's helper does, and it is what brings a
   4.2.4 install to 4.2.5). Fixed at the cause, the uninstall half of design 1 brought forward:
   Settings › Apps starts `finterm.exe --uninstall` (see `install-journey.md` section 6).

## Open questions (not explained; nothing is built on a guess about them)

- **CI, Linux: the uninstall's `--quit` does not reach the open finterm** (runs 46508372032,
  46513601029; passes locally). Commit 415357858 makes the uninstall report each `--quit`'s answer
  and uploads the AppImage before the check; the cause is to be read from that.
- **One Windows install that installed nothing** (2026-11-30, the old wizard). Suspect, unproven:
  security software stopping the hidden helper, which no longer exists.
- **Two finterm instances from one AppImage without FUSE** share one unpack folder [source: the launch
  script]; whether the first to exit removes it under the other is not tested.

## Promises, and the check that proves each

"Check" means automated, on the shipped file. **Gap** = no such check today.

| Promise | Linux / macOS | Windows |
|---|---|---|
| A first install works and starts | CI step | CI step |
| An update keeps the user's data | CI step | CI step |
| An interrupted update leaves a working copy | the helper's own test (its failure cases) | CI (killed mid-way) |
| Never back to an older version unasked | unit test | script test only — **gap** on the real installer |
| Uninstall removes the program and the Python tools, keeps the data | CI step | CI step |
| Uninstall removes the data on Yes | **gap** | **gap** |
| Uninstall closes a finterm left open | CI step (failing: see open questions) | CI step |
| A refusal says why, and nothing is changed | unit test | script test only — **gap** |
| The shipped file works by itself (no help from the build machine) | **gap** | **gap** (`--verbose`) |
| The user always sees what is happening | person (checklist) | person (checklist) |

## The design

### 1. One way to install, on every system: finterm installs itself

Windows gets what Linux and macOS have. The download is the app plus a small unpacker; started from
anywhere but its install folder it offers to install (the dialog that exists), and:

- **install** = copy to `%LOCALAPPDATA%\Programs\finterm`, write the Start-menu and desktop
  shortcuts and the Apps-list entry — in `Install.cpp`, beside the Linux and macOS code;
- **update** = the in-place updater that exists and is tested: the only way;
- **uninstall** = `finterm.exe --uninstall` (the Apps-list entry runs it); the folder is removed
  after exit by the updater's helper, which already swaps folders.

Removed: Qt IFW, the control script, PowerShell inside JavaScript, the maintenance tool, the wizard,
the stand-in test, and the cases that exist only because there are two mechanisms.

### 2. Checks: one script per promise, the same file in CI and by hand

- `checks/<promise>.sh|.ps1 <installer> <scratch folder>`; CI calls it, a person calls it.
- **Hermetic**: a clean environment (nothing from the build machine), started as a user starts it.
- **Isolated**: a check never shares an instance identity with a real session — it runs a copy at
  its own path, in its own profile (see evidence 8). On the owner's machine, quit/uninstall checks
  are not run while a finterm is open; CI machines are where they run.
- **Results, not logs**: the commands print a JSON report (and now what each `--quit` answered).
- **Each on a clean machine**, in parallel; one can be re-run alone, or against an existing build.
- **A check is merged only after it has been seen to fail** on a build known to be wrong, and has
  been run once by hand against the real installer.

### 3. Release: build once, publish what was tested

- Every system uploads its installer the moment it is packaged (done 2026-11-30, 415357858).
- One results screen per run: `.github/ci/run-results.sh` (written, tried on real runs).
- The tag publishes the files a green run made; it does not build again.
- A written checklist for what no machine can judge (below).

## Not doing

- Code signing; a sandbox or VM rig on the owner's PC; recovery machinery for windows of
  microseconds; support for policies no customer has. (The owner's "do not build" list.)
- Any further feature in the IFW path.

## Steps

| # | Step | Done when (observed) |
|---|---|---|
| 1 | Release what exists. Explain the Linux check failure first. | The Linux check's cause is read from a run and fixed where it is; one run is green on all jobs; a person has done the checklist on Windows and Linux. |
| 2 | Checks as scripts, hermetic, isolated; results screen in the run; close the gaps in the table. | Each check has been seen to fail on a wrong build and pass on a right one; the same file runs in CI and by hand; the workflow holds no test logic. |
| 3 | Windows self-install: a trial (unpacker, SmartScreen/antivirus, Apps entry and shortcuts from C++, taking over an IFW install), then the build. | Trial: a written result per question, each seen on a Windows machine. Build: every Windows row of the table passes on the self-installer; then IFW is removed. IFW stays until then. |
| 4 | Publish by promotion. | A tag publishes without building, and the published files' hashes equal the tested ones. |

## The person's checklist (10 minutes per system)

Get the build: `.github/ci/run-results.sh <branch>` prints the download commands.

**Windows** — start by double-click, not from a terminal:
1. The Welcome page appears at once and stays on screen through to "Finished".
2. Over an installed copy: the page says what it is doing ("Closing finterm…", "Removing the installed
   finterm… (your data is kept)…"); no other window opens; afterwards your data is there.
3. Click Cancel while it says "Removing…": note exactly what is said and what is left installed.
4. Settings › Apps › finterm › Uninstall: the data question comes first; after No, the program
   folder, Start-menu and desktop shortcuts are gone and `%LOCALAPPDATA%\finterm` keeps your data.
5. Any failure: `%TEMP%\finterm-setup.log` exists and says what ran.

**Linux** — the downloaded AppImage, on the desktop:
1. Double-click → Install → finterm opens from the menu entry.
2. About › "Uninstall finterm…" with a second profile open: both close, the program and menu entry
   are gone, the data folder stays.

# Install, update, uninstall and release: a design assessment

Status: assessment and proposal, 2026-11-30. Nothing here is built. Each statement is marked
**[measured]** (seen happen), **[source]** (read in code, not seen happen) or **[judgement]**.
Asked for by the owner after four days of installer fixes: is the design wrong, or the code?

## Verdict

The Linux and macOS design is sound. The Windows design and the test/release design are the
cause of most of the trouble, and more fixes inside them will keep producing glitches.

| Part | Verdict | Why |
|---|---|---|
| Linux / macOS install, uninstall | Sound | finterm installs itself, in C++, with unit tests. |
| In-place update (all three) | Sound | One helper per system, atomic swap, rollback; tested end to end. |
| Windows install / uninstall | **Wrong shape** | A second mechanism (Qt IFW + script + PowerShell) beside the one that works. |
| Tests of the installers | **Wrong shape** | Inline in CI, not runnable locally, lean on the build machine, assert on logs. |
| Release | Needs two changes | Rebuilds on the tag; artifacts wait for the checks. |

## What the evidence says

1. **Two mechanisms, and the defects follow the second one.** [source: the Windows session's
   handoff list and this week's commits] The installer-specific defects sit in the IFW path: uninstall
   hooks that never ran, `rmdir` that never removed, a reserved word that stopped a script, the
   relative Start-menu path, the wizard working before it was visible, refusals that did not close
   it. The Linux/macOS path had review findings but no failure a user reported. (The quit hang was
   in the app itself, on every system.)
2. **The Windows script cannot be tested as written.** [source] It runs inside IFW's engine; our test
   replaces IFW with stand-ins we wrote. Twice the stand-ins said what we believed, not what IFW does.
3. **Windows has two of everything.** [source] Two ways to update (the wizard over a copy; the
   in-app updater), and the updater carries the wizard's maintenance tool forward unchanged — so an
   uninstall fix never reaches a user who updates in-app. Moving the uninstall into `finterm.exe`
   (2026-11-30) fixes that one case; the structure remains.
4. **The checks are not hermetic.** [measured] The shipped AppImage has only the `xcb` display plugin;
   CI's `--install`/`--uninstall` checks pass because the build machine's Qt supplies `offscreen`.
   Every wizard run in CI passes `--verbose`, a path a user never takes.
5. **The checks are code nobody can run.** [measured] About 1,900 lines of inline shell in the
   workflow. Two checks I wrote on 2026-11-30 were wrong (a process name, a `TMPDIR`), found only by
   hour-long runs. A third failure of the same check is not yet explained.
6. **One long chain.** [measured] Each Windows check runs on what the previous one left. That is how
   the quit hang was found (a purge had removed Python), by accident — and how one check's leftovers
   can fail the next.
7. **A person waits for everything.** [measured] Linux and macOS upload their installer only after
   30+ minutes of checks; the tag builds everything again (31–40 min) after a branch already passed.

## Proposed design

### 1. One way to install, on every system: finterm installs itself

Windows gets what Linux and macOS have. The download is the app plus a small unpacker; started from
anywhere but its install folder it offers to install (the dialog that exists today), and:

- **install** = copy to `%LOCALAPPDATA%\Programs\finterm`, write the Start-menu and desktop
  shortcuts and the Apps-list entry — in `Install.cpp`, beside the Linux and macOS code;
- **update** = the in-place updater that exists and is tested (`apply-update.ps1`): the only way;
- **uninstall** = `finterm.exe --uninstall` (the Apps-list entry runs it), as on Linux and macOS;
  the folder itself is removed after exit by the updater's helper, which already swaps folders.

Gone: Qt IFW, the control script, PowerShell written inside JavaScript, the maintenance tool, the
wizard, the "two installs share the data" cases, the stand-in test. One code path, unit-tested in
C++, with one dialog whose window and progress are ours.

What is new and must be proven before committing to it [judgement — needs a spike, 1–2 days]:
- the unpacker (a free self-extracting archive, e.g. 7-Zip's) and how SmartScreen and antivirus
  treat it compared with today's installer;
- writing the Apps entry and shortcuts from C++;
- taking over from an IFW install (run its old uninstaller once, as today).

### 2. Checks are scripts in the repo, one per promise, runnable anywhere

- One script per scenario (`install`, `update over a copy`, `uninstall with finterm open`, …), taking
  the installer and a scratch folder. CI calls it; a person calls the same file.
- **Hermetic**: the shipped file runs with a clean environment (nothing from the build machine), and
  the way a user starts it (no extra flags).
- **Assert on results, not logs**: the commands already print a JSON report; checks read that.
- **Each scenario on a clean machine**, in parallel; one can be re-run alone, or against an existing
  build without rebuilding.
- A check is merged only after it has been seen to fail on a known-bad build.
- With self-install on Windows, most Windows scenarios become the same scripts as Linux's.

### 3. Release: build once, publish what was tested

- Each system uploads its installer the moment it is packaged (Linux ≈15 min, macOS ≈6, Windows ≈22
  with the OpenSSL cache [measured: that step fell from 8 min 13 s to 27 s]).
- One results page per run: every check, what failed and why, the download commands
  (`.github/ci/run-results.sh`, written and tried on real runs; not yet committed).
- The tag publishes the files a green run already made instead of building again.
- A short checklist for what no machine can judge: how the dialog looks, Cancel, a double-click start.

## What stays as it is

- The data folder holding both the user's data and the Python tools: one owner, removed together on
  request; the special cases around it disappear with the second install mechanism.
- One instance per profile, and `--quit`. [measured: it works; it needs the common temp folder, which
  finterm never changes.]
- Unsigned installers, said plainly in the README.

## Order, if approved

1. Stop adding to the IFW path. Release what is green now, after a person has watched it on Windows.
2. Checks as scripts + hermetic + results page + early uploads (no product change).
3. The Windows self-install spike; then build it behind the existing tests; then remove IFW.
4. Publish-by-promotion.

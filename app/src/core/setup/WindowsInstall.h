#pragma once
// Windows: the installed copy, its place in Settings › Apps, and its removal.
//
// The wizard (Qt IFW) installs finterm and lists it in Settings › Apps with
// the wizard's own maintenance tool as the uninstaller. That tool is not part
// of a version: an in-place update carries it forward as it was installed, so
// it stays the version the wizard once put there. The uninstall is therefore
// finterm's own, as on Linux and macOS (`finterm.exe --uninstall`), and the
// installed finterm names itself as the Apps entry's uninstaller — whichever
// way it got there (the wizard, or an update put in by an older version).
//
// A program cannot delete the folder it runs from: the folder, its shortcuts
// and its Apps entry go once this process has exited, by a small script
// (remove-program.ps1) — all of them, or, with the folder in use, none.
//
// Per-user installs only (the Apps entry under HKCU): a machine-wide copy
// from before 4.1.0 keeps the wizard's uninstaller. Everything here is a
// no-op off Windows.

#include <QString>

namespace finterm::install::win {

/// Windows PowerShell by its full path — not whatever "powershell" the user's
/// PATH finds (or not).
QString powershell();

/// The folder this process runs from is an install Settings › Apps lists
/// (never a build folder or an unpacked copy).
bool installed();

/// Settings › Apps' Uninstall starts this finterm (`--uninstall --ask`): at
/// every start. Quick no-op when it already does, or when not installed().
/// (A version put back by the updater's rollback gets the wizard's tool named
/// again — apply-update.ps1 — for the one before 4.2.5 has no uninstall.)
void claim_uninstall();

/// Another finterm installed on this machine — it shares the data and the
/// Python tools, which an uninstall then keeps. Its folder, "" for none.
QString other_install();

/// The removal can be done (its script written, PowerShell runs and is not
/// restricted): asked before anything is removed. "" when it can, else why not.
QString prepare_removal();

/// Start the removal of the program folder, its shortcuts and its Apps
/// entry; it waits for this process to exit. `message`: said in a message
/// box once the program is gone ("" for no window at all, as on the command
/// line). False when it could not be started.
bool remove_program_after_exit(const QString& message);

} // namespace finterm::install::win

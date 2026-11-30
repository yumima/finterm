// controlscript.qs — finterm's QtIFW control script (embedded in the
// installer: CPACK_IFW_PACKAGE_CONTROL_SCRIPT).
//
// Windows: running the installer over an installed finterm updates it — in
// the wizard when the user agrees, on the command line with UpdateExisting=
// true. The installed copy (and an older one in Program Files, 4.0.10 and
// before) is removed by its own uninstaller, which keeps the user's data (its
// question defaults to No; --default-answer takes it), then this one installs.
//
// Why here, and how (Qt IFW 4.7/4.8 source):
//   - IFW refuses a folder that holds its maintenance tool
//     (installationAllowedToDirectory: TargetDirectoryInUse, whatever the
//     answer). The command line checks it right after loading this script and
//     before any component script; the GUI on the folder page (hidden: the
//     wizard is Welcome → Ready → Installing → Finished, see Controller).
//   - GUI: the update runs from the introduction page (the wizard is up, and
//     the user is asked).
//   - Command line: this script is loaded for every command (install, search,
//     create-offline, …) and is not told which, so it removes nothing unless
//     asked: `setup.exe install UpdateExisting=true …` (a key=value argument
//     IFW sets as a value before this script loads). A custom folder is
//     given the same way, TargetDir=<folder>: --root is applied only after
//     this script has run, and the install takes the TargetDir value too.
//     Without UpdateExisting nothing is
//     removed and an installed finterm stops the install: in the target folder
//     by IFW's own check ("contains an installation"), elsewhere — an old
//     Program Files copy, or one in a folder of its own that Windows' Apps
//     list knows — by the refusal below.
//   - An uninstaller removes itself after it exits, from %TEMP%\uninstall.vbs:
//     it deletes the maintenance tool, then the whole target folder
//     (RemoveTargetDir, on: CMakeLists.txt). Installing before that is done
//     would have new files deleted under it — so the update waits until the
//     folder is gone.
//   - Stopping: IFW resets the status when it fetches the packages
//     (fetchRemotePackagesTree: Running), so an interrupt from here does not
//     stop a command-line install. A refusal is recorded instead —
//     FintermInstallRefused — and installscript.qs's createOperations throws
//     on it, which ends the install either way.
//
// - The uninstall (Settings › Apps' maintenance tool, or `purge`): IFW's
//   maintenance tool loads this script, never installscript.qs — see
//   "Uninstall" below: finterm closed, the Python tools removed, the data
//   on Yes.
//
// The installer is Windows-only (release.yml builds it there alone; Linux's
// AppImage and macOS's disk image uninstall with `finterm --uninstall`). The
// install rules return at once elsewhere; the uninstall's helpers keep their
// macOS and Linux branches.

var updateDone = false;

function Controller()
{
    // The maintenance tool (Settings › Apps' uninstall, or `purge`): this
    // script is the one it loads ("Uninstall", below). Connected whatever it
    // was started for — its first page may only then choose "Remove all
    // components"; IFW emits these only for that removal, not for a change of
    // components (the one component can't be deselected alone: finterm is
    // that component, and removing it is "Remove all"). The 1-arg form:
    // (thisObj, fn) silently does nothing on some of IFW's QJSEngines.
    if (!installer.isInstaller()) {
        installer.uninstallationStarted.connect(onUninstallationStarted);
        installer.uninstallationFinished.connect(onUninstallationFinished);
        return;
    }
    if (systemInfo.kernelType !== "winnt")
        return;
    if (!installer.isCommandLineInstance()) {
        // The wizard is Welcome → Installing → Finished ("Run finterm now"):
        // nothing to choose. One component (no selection); the AGPL asks
        // nothing of someone who only runs the program (no acceptance; the
        // licence is in the install folder and in About); one shortcut
        // folder; and the folder is the per-user one, or the one the
        // installed copy is in (an update — TargetDir= on the command line
        // still chooses another).
        installer.setDefaultPageVisible(QInstaller.TargetDirectory, false);
        installer.setDefaultPageVisible(QInstaller.ComponentSelection, false);
        installer.setDefaultPageVisible(QInstaller.LicenseCheck, false);
        installer.setDefaultPageVisible(QInstaller.StartMenuSelection, false);
        // That page is what makes @StartMenuDir@ a full path (the user's Start
        // menu + the folder name) as it is left. Hidden, it stayed the bare
        // name: the shortcut went to "finterm/finterm.lnk", relative to
        // wherever the installer ran — "Error during installation process" in
        // the wizard (2026-11-29), or a link outside the Start menu. As the
        // command line has it: the per-user Start menu's Programs folder.
        // (Only with that folder known: "" + "/finterm" is the drive's root.)
        var startMenu = String(installer.value("StartMenuDir") || "finterm");
        var programs = String(installer.value("UserStartMenuProgramsPath") || "");
        if (!/[\\/]/.test(startMenu) && programs)
            installer.setValue("StartMenuDir", programs + "/" + startMenu);
        else if (!programs)
            console.log("[finterm] no UserStartMenuProgramsPath: the Start-menu folder is left as IFW has it");
        // The ready page stays: entering it, IFW works out what to install
        // and checks the free space. It goes on by itself; with too little
        // space IFW says so there and its button stays off.
        return; // the update: from the introduction page
    }
    if (/^(1|true|yes)$/i.test(String(installer.value("UpdateExisting") || "")))
        updateExisting();
    else
        refuseOverExisting();
}

Controller.prototype.IntroductionPageCallback = function()
{
    if (systemInfo.kernelType === "winnt" && installer.isInstaller() && !updateDone) {
        updateExisting();
        if (!installer.value("FintermInstallRefused"))
            checkTargetFolder();
    }
};

Controller.prototype.ReadyForInstallationPageCallback = function()
{
    if (systemInfo.kernelType === "winnt" && installer.isInstaller() && !installer.isCommandLineInstance())
        gui.clickButton(buttons.NextButton); // as the CI run does (ifw-gui-clicks.qs)
};

// ---------------------------------------------------------------------------
// No "@" in anything given to installer.execute: IFW replaces every
// "@<text>@" in its arguments with the installer value of that name — empty
// for none — so PowerShell's @(...) arrays were cut out of the commands (the
// Apps-list lookup never ran, 4.2.4 and before). test_installscript.js checks.
// ---------------------------------------------------------------------------
// Windows' own tools, by full path — never whatever PATH finds first: a broken
// PATH made every call fail without a word (finterm "not running", the wait
// over at once), and a planted copy earlier on it would run instead.
// (These, through registeredInstalls, kept identical in installscript.qs;
// test_installscript.js checks.)
// ---------------------------------------------------------------------------

function winTool(name)
{
    var root = (installer.environmentVariable("SystemRoot") || installer.environmentVariable("windir") ||
                "C:\\Windows").replace(/[\\\/]+$/, "");
    return root + (name === "powershell.exe" ? "\\System32\\WindowsPowerShell\\v1.0\\" : "\\System32\\") + name;
}

// [stdout, exit code], or null when the program could not be started — a
// failure to report, never an answer.
function run(program, args)
{
    var r = installer.execute(program, args);
    if (!r || r.length === 0) {
        console.log("[finterm] could not start " + program);
        return null;
    }
    return [String(r[0]), r.length > 1 ? Number(r[1]) : 0];
}

function toWin(path)
{
    return String(path).replace(/\//g, "\\");
}

function psQuote(s)
{
    // An "@" as [char]64: IFW replaces "@...@" in installer.execute's
    // arguments, and a path may hold two (a folder, a user name).
    var parts = String(s).replace(/'/g, "''").split("@");
    return parts.length === 1 ? "'" + parts[0] + "'" : "('" + parts.join("' + [char]64 + '") + "')";
}

function powershell(command)
{
    return run(winTool("powershell.exe"), ["-NoProfile", "-ExecutionPolicy", "Bypass", "-Command", command]);
}

// The wizard can't repaint while installer.execute waits (QProcess::
// waitForFinished, no event loop), so in the wizard a removal says what it is
// doing in a small window of its own: a PowerShell of its own, started hidden,
// that closes when the PowerShell doing the work has exited — however it
// exits. Only where .NET is allowed (FullLanguage); on the command line,
// nothing. No double quotes (see removeInstall).
function busyWindow(text)
{
    if (installer.isCommandLineInstance())
        return "";
    var window = "Add-Type -AssemblyName System.Windows.Forms, System.Drawing; " +
        "$f = New-Object Windows.Forms.Form; $f.Text = 'finterm'; $f.ClientSize = New-Object Drawing.Size(440, 96); " +
        "$f.StartPosition = 'CenterScreen'; $f.TopMost = $true; $f.FormBorderStyle = 'FixedDialog'; " +
        "$f.ControlBox = $false; $l = New-Object Windows.Forms.Label; $l.Text = " + psQuote(text) + "; " +
        "$l.SetBounds(16, 14, 408, 40); $b = New-Object Windows.Forms.ProgressBar; $b.Style = 'Marquee'; " +
        "$b.SetBounds(16, 60, 408, 18); $f.Controls.Add($l); $f.Controls.Add($b); " +
        "$t = New-Object Windows.Forms.Timer; $t.Interval = 400; " +
        // The process held once (not looked up by its number each time: a
        // number reused by another program would keep the window up).
        "$t.Add_Tick({ if ($w.HasExited) { $f.Close() } }); " +
        "$t.Start(); [Windows.Forms.Application]::Run($f)";
    window = "$w = Get-Process -Id FINTERMPID -ErrorAction SilentlyContinue; if (-not $w -or $w.HasExited) { exit }; " + window;
    return "if ($ExecutionContext.SessionState.LanguageMode -eq 'FullLanguage') { try { " +
        "$bw = " + psQuote(window) + ".Replace('FINTERMPID', [string]$PID); " +
        "Start-Process -WindowStyle Hidden -FilePath (Join-Path $PSHOME 'powershell.exe') -ArgumentList " +
        "'-NoProfile', '-ExecutionPolicy', 'Bypass', '-EncodedCommand', " +
        "([Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($bw))) } catch { } }; ";
}

// Where Windows' Apps list says this user has finterm installed: IFW
// registers each install in HKCU with its InstallLocation (a folder chosen
// in the wizard too), under the names finterm has had (io.github.yumima.
// finterm until 4.2.1). Escaped by PowerShell, so any characters survive the
// console. Every case said: no Uninstall key is an empty list; an entry that
// can't be read is skipped and the list marked partial (registeredPartial);
// null when the list can't be opened or no entry could be read. Cmdlets,
// [uri] and [string] only (a restricted PowerShell allows them). Asked once.
// Not HKLM: a machine-wide install (before 4.1.0) is found at the fixed
// Program Files path only — one an administrator put elsewhere is not.
var registered, registeredPartial = false;
function registeredInstalls()
{
    if (registered !== undefined)
        return registered;
    var r = powershell("$r = 'HKCU:\\Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall'; " +
        "$root = Get-Item -LiteralPath $r -ErrorAction SilentlyContinue -ErrorVariable e0; " +
        "if (-not $root) { if (($e0 | Where-Object { -not ($_.FullyQualifiedErrorId -like 'PathNotFound*') } | " +
        "Measure-Object).Count) " +
        "{ 'UNREADABLE'; exit 1 }; exit 0 }; " +
        "$keys = Get-ChildItem -LiteralPath $r -ErrorAction SilentlyContinue -ErrorVariable ev; " +
        "$bad = ($ev | Measure-Object).Count; $read = 0; " +
        "foreach ($key in $keys) { $k = $null; " +
        "try { $k = Get-ItemProperty -LiteralPath $key.PSPath -ErrorAction Stop; $read++ } catch { $bad++ }; " +
        "if ($k -and $k.InstallLocation -and ('finterm', 'io.github.yumima.finterm') -contains $k.DisplayName) " +
        "{ 'L ' + [uri]::EscapeDataString([string]$k.InstallLocation) } }; " +
        "if ($bad -gt 0 -and $read -eq 0) { 'UNREADABLE'; exit 1 }; if ($bad -gt 0) { 'PARTIAL' }; exit 0");
    if (r === null || r[1] !== 0) {
        console.log("[finterm] the Apps list could not be read");
        return (registered = null);
    }
    registered = [];
    var lines = r[0].split(/\r?\n/);
    for (var i = 0; i < lines.length; ++i) {
        var line = lines[i].trim();
        if (line === "PARTIAL") {
            registeredPartial = true;
            console.log("[finterm] some Apps entries could not be read");
        } else if (line.indexOf("L ") === 0) {
            try {
                registered.push(decodeURIComponent(line.substring(2)).replace(/\\/g, "/").replace(/\/+$/, ""));
            } catch (e) {
                registeredPartial = true;
                console.log("[finterm] an Apps entry could not be read: " + line);
            }
        }
    }
    return registered;
}

// ---------------------------------------------------------------------------

// Remove the installation in `dir` by its own uninstaller — only if the folder
// can be removed now: Windows won't rename a folder something runs from
// (finterm, an uninstaller window left open — anyone's, elevated or not), so
// it is renamed aside and back first. Grace for a program still closing: two
// seconds at the wizard's first try (the user is asked, and it tries again),
// ten after that and on the command line (it can't ask); ten for the move
// back, which must not fail.
// One PowerShell script; for Program Files it runs elevated as a whole (the
// rename needs it too).
//
// Processes start through [Diagnostics.Process]::Start: it keeps the handle
// from the start (WaitForExit and ExitCode hold however fast the program
// ends), waits for that process only (Start-Process -Wait would also wait
// for the uninstaller's uninstall.vbs, unbounded — the folder wait after it
// is bounded), and a declined elevation prompt is its Win32Exception 1223.
// Exit codes, kept clear of the uninstaller's (IFW's 0..6):
var removeCodes = { purgeFailed: 101, inUse: 103, notBack: 104, toolNotStarted: 105, checkInTheWay: 106,
                    notPermitted: 107, notElevated: 109, restricted: 110 };

// PowerShell: start `file` with `args` (one string), `verb` ("" or "runas"),
// wait for it; $code = its exit code, or $failed = the start's Win32 error.
function psStart(file, args, verb)
{
    return "$code = $null; $failed = $null; try { $si = New-Object Diagnostics.ProcessStartInfo; " +
           "$si.FileName = " + file + "; $si.Arguments = " + args + "; $si.UseShellExecute = $true; " +
           (verb ? "$si.Verb = '" + verb + "'; " : "") +
           "$pr = [Diagnostics.Process]::Start($si); $pr.WaitForExit(); $code = $pr.ExitCode } " +
           "catch [ComponentModel.Win32Exception] { $failed = $_.Exception.NativeErrorCode } " +
           "catch { $failed = -1 }; ";
}

// `grace`: the rename test's seconds (see above).
function removeInstall(dir, grace)
{
    var d = toWin(dir), tool = toWin(dir + "/FintermMaintenanceTool.exe"), c = removeCodes;
    var tryMove = function(from, to, tries) {
        return "$ok = $false; for ($i = 0; $i -lt " + tries + " -and -not $ok; $i++) { try { [IO.Directory]::Move(" +
               from + ", " + to + "); $ok = $true } catch { Start-Sleep -Milliseconds 250 } }; ";
    };
    // A PowerShell restricted by policy (Constrained Language) blocks the
    // .NET calls below: said as such, rather than as "in use" — checked first
    // in each script (the elevated one's wrapper too).
    var full = "if ($ExecutionContext.SessionState.LanguageMode -ne 'FullLanguage') { exit " + c.restricted + " }; ";
    var script = full + "$d = " + psQuote(d) + "; $t = $d + '.finterm-check'; " +
        "if (Test-Path -LiteralPath $t) { exit " + c.checkInTheWay + " }; " +
        tryMove("$d", "$t", grace * 4) + "if (-not $ok) { exit " + c.inUse + " }; " +
        tryMove("$t", "$d", 40) + "if (-not $ok) { exit " + c.notBack + " }; " +
        // FintermUpdate=true: the uninstaller keeps the Python tools (an
        // update, not an uninstall — installscript.qs).
        psStart(psQuote(tool), "'purge FintermUpdate=true --default-answer --confirm-command'", "") +
        "if ($failed -ne $null) { exit " + c.toolNotStarted + " }; if ($code -ne 0) { exit " + c.purgeFailed + " }; " +
        "exit 0";
    var busy = busyWindow("Removing the installed finterm from " + d + " (your data is kept)…");
    if (!inProgramFiles(dir))
        return powershell(busy + script);
    // Elevated: the old install was made by an administrator. The script
    // has no double quotes, so it travels as one -Command "…" argument.
    return powershell(full + busy + psStart(psQuote(winTool("powershell.exe")),
                              psQuote("-NoProfile -ExecutionPolicy Bypass -Command \"" + script + "\""), "runas") +
                      "if ($failed -eq 1223) { exit " + c.notPermitted + " }; " +
                      "if ($failed -ne $null) { exit " + c.notElevated + " }; exit $code");
}

// Where a finterm installation can be — the target folder, the per-user one,
// an old Program Files one, and any the Apps list has — each once, with
// forward slashes. An Apps list that can't be read, or only partly, leaves
// the usual folders and the entries read: refusing every install where it
// can't be read would block installing.
function installCandidates()
{
    var raw = [installer.value("TargetDir"), installer.environmentVariable("LOCALAPPDATA") + "/Programs/finterm",
               installer.environmentVariable("ProgramFiles") + "/finterm"].concat(registeredInstalls() || []);
    var out = [], seen = {};
    for (var i = 0; i < raw.length; ++i) {
        var dir = String(raw[i] || "").replace(/\\/g, "/").replace(/\/+$/, "");
        if (dir && !seen[dir.toLowerCase()]) {
            seen[dir.toLowerCase()] = true;
            out.push(dir);
        }
    }
    return out;
}

// The folder page is hidden, and with it IFW's question about a folder that
// already holds files: asked here. An uninstall removes the whole folder
// (RemoveTargetDir), so files that are not finterm's would go with it.
function checkTargetFolder()
{
    var dir = String(installer.value("TargetDir") || "");
    if (!dir || !installer.fileExists(dir))
        return;
    var r = powershell("if (Get-ChildItem -LiteralPath " + psQuote(toWin(dir)) + " -Force -ErrorAction Stop | " +
                       "Select-Object -First 1) { exit 1 } else { exit 0 }");
    if (r === null)
        return cannotCheck("look into " + toWin(dir));
    if (r[1] === 0)
        return; // there, and empty
    // finterm's program without its uninstaller: a removal that didn't finish.
    var leftover = installer.fileExists(dir + "/finterm.exe");
    var answer = QMessageBox.question("finterm.install.not_empty", "The folder isn't empty",
        toWin(dir) + (leftover
            ? " holds what is left of an earlier finterm (its uninstaller is gone), and may hold other files.\n\n" +
              "finterm installs into a folder of its own: uninstalling it later removes that folder with everything " +
              "in it. Install there anyway?"
            : " already holds files, and it is not a finterm installation.\n\nfinterm installs into a folder of " +
              "its own: uninstalling it later removes that folder with everything in it. Install there anyway?"),
        QMessageBox.Yes | QMessageBox.No, QMessageBox.No);
    if (answer !== QMessageBox.Yes)
        refuse("The folder " + toWin(dir) + (leftover ? " holds an earlier finterm's files" : " holds other files") +
               "; nothing was installed. Empty or rename it, then run this installer again.", "", "", true);
}

// Every finterm installation found.
function existingInstalls()
{
    var found = installCandidates().filter(function(dir) {
        return installer.fileExists(dir + "/FintermMaintenanceTool.exe");
    });
    // Program Files first: in use, nothing is touched yet; a per-user copy in
    // use after it leaves a working finterm.
    return found.filter(inProgramFiles).concat(found.filter(function(d) { return !inProgramFiles(d); }));
}

// A copy an interrupted update left renamed aside (<install>.finterm-check):
// to be put back by hand before anything installs.
function strandedCopy()
{
    var found = installCandidates().filter(function(dir) {
        return installer.fileExists(dir + ".finterm-check/FintermMaintenanceTool.exe");
    });
    return found.length > 0 ? found[0] : "";
}

function strandedText(dir)
{
    var admin = inProgramFiles(dir) ? " (as an administrator)" : "";
    if (installer.fileExists(dir + "/FintermMaintenanceTool.exe")) // installed there again since
        return "An interrupted update left an old copy of finterm in " + toWin(dir) + ".finterm-check. Delete it" +
               admin + ", then run this installer again.";
    return "An interrupted update left finterm in " + toWin(dir) + ".finterm-check. Rename it back to " + toWin(dir) +
           admin + ", then run this installer again.";
}

function inProgramFiles(dir)
{
    var pf = String(installer.environmentVariable("ProgramFiles") || "").replace(/\\/g, "/").toLowerCase();
    return pf.length > 0 && dir.toLowerCase().indexOf(pf + "/") === 0;
}

// Nothing installs: recorded (installscript.qs's createOperations throws on
// it), and — when `tell` — said, and the wizard closed.
function refuse(text, id, title, tell)
{
    console.log("[finterm] refused" + (id ? " (" + id + ")" : "") + ": " + text);
    installer.setValue("FintermInstallRefused", text);
    if (!tell)
        return;
    if (id)
        QMessageBox.critical(id, title, text, QMessageBox.Ok);
    if (installer.isCommandLineInstance())
        installer.interrupt();
    else
        gui.rejectWithoutPrompt();
}

function stop(id, title, text)
{
    refuse(text, id, title, true);
}

function cannotCheck(what)
{
    stop("finterm.install.cannot_check", "finterm could not be installed",
         "The installer could not " + what + " (a Windows tool in " +
         toWin(installer.environmentVariable("SystemRoot") || "C:\\Windows") + " did not start or failed).");
}

// The command line without UpdateExisting: nothing is removed, and nothing
// installs beside or over an installed finterm. Recorded, not shown — a search or create-offline loads this
// too; an install stops on it (createOperations: the reason is its error),
// unless IFW's own folder check stopped it first.
function refuseOverExisting()
{
    var stranded = strandedCopy();
    if (stranded)
        return refuse(strandedText(stranded));
    var dirs = existingInstalls();
    if (dirs.length > 0)
        refuse("finterm is already installed in " + toWin(dirs.join(", ")) + ". To update it unattended, add " +
               "UpdateExisting=true (setup.exe install UpdateExisting=true --accept-licenses --default-answer " +
               "--confirm-command).");
}

// The update (the GUI, or the command line with UpdateExisting). Returns when
// this install may go ahead; anything else is refused.
function updateExisting()
{
    updateDone = true;
    var stranded = strandedCopy();
    if (stranded)
        return stop("finterm.install.update_failed", "finterm could not be updated", strandedText(stranded));
    var dirs = existingInstalls();
    if (dirs.length === 0)
        return;
    var anyProgramFiles = false, list = "";
    for (var i = 0; i < dirs.length; ++i) {
        anyProgramFiles = anyProgramFiles || inProgramFiles(dirs[i]);
        list += "\n" + toWin(dirs[i]);
    }
    console.log("[finterm] existing installation(s): " + dirs.join(", "));
    var answer = QMessageBox.question(
        "finterm.install.update", "Update finterm",
        "finterm is already installed in:" + list + "\n\n" +
        "This installer replaces it with finterm " + installer.value("ProductVersion") + ": the installed copy " +
        "is removed now, then this one is installed in its place (one in Program Files moves to your own " +
        "programs folder). Your data, settings and saved keys are kept — if you stop " +
        "the installer after this, run it again to install finterm." +
        (anyProgramFiles ? "\n\nA copy in Program Files, shared by every user of this computer, is removed with " +
                           "Windows' permission." : ""),
        QMessageBox.Yes | QMessageBox.No, QMessageBox.Yes);
    if (answer !== QMessageBox.Yes)
        return refuse("The update was declined; finterm stays as it was.", "", "", true);

    for (var j = 0; j < dirs.length; ++j) {
        var dir = dirs[j];
        // Its maintenance tool already gone: its uninstaller is removing it
        // (one left open, closed meanwhile) — only wait for that.
        for (var tries = 0; installer.fileExists(dir + "/FintermMaintenanceTool.exe"); ++tries) {
            var r = removeInstall(dir, tries > 0 || installer.isCommandLineInstance() ? 10 : 2);
            var code = r === null ? null : r[1], c = removeCodes, here = toWin(dir);
            console.log("[finterm] removing " + dir + ": " + (code === null ? "could not start" : "exit " + code));
            if (code === 0)
                break;
            if (code === null)
                return cannotCheck("remove the installed copy in " + here);
            var failed = function(why) {
                return stop("finterm.install.update_failed", "finterm could not be updated",
                            "The installed finterm in " + here + " " + why);
            };
            var byHand = ". Uninstall it from Settings > Apps (answer No when asked to remove your data — this " +
                         "version keeps it), then run this installer again.";
            if (code === c.notPermitted)
                return failed("was not removed: Windows' permission was not given" + byHand);
            if (code === c.restricted)
                return failed("was not removed: PowerShell is restricted on this computer (Constrained Language " +
                              "mode)" + byHand);
            if (code === c.notElevated)
                return failed("was not removed: it could not be run with Windows' permission" + byHand);
            if (code === c.toolNotStarted)
                return failed("was not removed: its uninstaller did not start" + byHand);
            if (code === c.checkInTheWay)
                return failed("was not removed: " + here + ".finterm-check, left by an interrupted update, is in " +
                              "the way. Delete it, then run this installer again.");
            if (code === c.notBack)
                return stop("finterm.install.update_failed", "finterm could not be updated", strandedText(dir));
            if (code === c.purgeFailed)
                return failed("could not be removed (its uninstaller failed)" + byHand);
            if (code !== c.inUse)
                return failed("could not be removed (error " + code + ")" + byHand);
            // In use: finterm, an uninstaller window left open, or another
            // program with a file of it open.
            var inUse = here + " is in use — finterm, a finterm uninstaller window, or another program has it " +
                        "open" + (inProgramFiles(dir) ? " (perhaps another user's)" : "") + " — or it can't be renamed.";
            if (tries >= 2 || installer.isCommandLineInstance())
                return stop("finterm.install.in_use", "finterm is in use",
                            inUse + " Close it, then run this installer again.");
            QMessageBox.warning("finterm.install.in_use_ask", "finterm is in use",
                                inUse + " Close it (every window), then click OK.", QMessageBox.Ok);
            // An uninstaller window closed: its uninstall.vbs takes the tool
            // (retrying each second), then the folder — five seconds for that,
            // so the folder is waited for rather than run into.
            powershell("for ($i = 0; (Test-Path -LiteralPath " + psQuote(toWin(dir + "/FintermMaintenanceTool.exe")) +
                       ") -and $i -lt 20; $i++) { Start-Sleep -Milliseconds 250 }");
        }
        // Until its uninstall.vbs has removed the folder: seconds, normally; a
        // minute at most (the wizard waits with it) — longer means a file is
        // held open, and the message says so.
        var waited = powershell(busyWindow("Finishing the removal of " + toWin(dir) + "…") +
                                "for ($i = 0; (Test-Path -LiteralPath " + psQuote(toWin(dir)) + ") -and $i -lt 240; " +
                                "$i++) { Start-Sleep -Milliseconds 250 }");
        if (waited === null || waited[1] !== 0)
            return cannotCheck("wait for the installed copy's removal");
        if (installer.fileExists(dir))
            return stop("finterm.install.update_incomplete", "finterm could not be updated",
                        "The installed finterm was uninstalled, but its folder " + toWin(dir) + " is still there " +
                        "(a file in it may be open). Close what uses it, delete the folder, then run this installer " +
                        "again. Your data is kept — it is not in that folder.");
    }
    // Into the folder the installed copy was in — unless that was Program
    // Files (finterm installs per user now) or a folder was asked for
    // (TargetDir= differs from the default). TargetDir= naming the default
    // folder itself can't be told from no TargetDir= (IFW gives the script
    // the value only): to move a copy back there, uninstall it first.
    var standard = (installer.value("HomeDir") + "/AppData/Local/Programs/finterm").replace(/\\/g, "/");
    var asked = String(installer.value("TargetDir") || "").replace(/\\/g, "/").replace(/\/+$/, "");
    if (asked.toLowerCase() === standard.toLowerCase()) {
        var keep = dirs.filter(function(dir) { return !inProgramFiles(dir); })[0];
        if (keep && keep.toLowerCase() !== standard.toLowerCase()) {
            installer.setValue("TargetDir", keep);
            console.log("[finterm] installing into the folder it was in: " + keep);
        }
    }
    console.log("[finterm] previous install(s) removed; installing.");
}

// ===========================================================================
// Uninstall — the maintenance tool's (Settings › Apps, or `purge`)
// ===========================================================================
// IFW's maintenance tool loads this control script when it uninstalls, and
// never the component script (installscript.qs): no "[finterm] Component()"
// line in a GUI or a purge uninstall's verbose log (measured 2026-11-29).
// These lived there and so never ran — finterm was not closed (IFW moved the
// running finterm.exe to %TEMP%, or across drives could not, and left the
// folder), the data question was never asked and the Python tools stayed.
// Controller() connects them in the maintenance tool.
//
// Data locations cleaned on uninstall (on Yes):
//   Windows : %LOCALAPPDATA%\finterm\ and \finterm-backups\ (Start fresh)
//             %LOCALAPPDATA%\com.fincept.terminal\
//             %LOCALAPPDATA%\Fincept\*                  (legacy)
//             %LOCALAPPDATA%\FinceptTerminal\*          (legacy)
//             %APPDATA%\Fincept\*                       (QSettings roaming)
//             HKCU\Software\Fincept                     (registry)
//             Windows Credential Manager: FinceptTerminal/*
//             %TEMP%\fincept_*
//   macOS   : ~/Library/Application Support/com.fincept.terminal/
//             ~/Library/Preferences/com.fincept.FinceptTerminal.plist
//             ~/Library/Preferences/Fincept.plist (if present)
//             Keychain: com.fincept.terminal service entries
//             $TMPDIR/fincept_*, /tmp/fincept_*
//   Linux   : ~/.local/share/com.fincept.terminal/
//             ~/.config/Fincept/
//             /tmp/fincept_*
//             ~/.local/share/applications/fincept-terminal.desktop
//

// ---------------------------------------------------------------------------
// Windows: another finterm install on this machine (an old Program Files one
// beside the per-user one, one in a folder of its own) shares the data — its
// uninstall never offers to remove it.
// ---------------------------------------------------------------------------

// Another install's folder, "" for none — or null when that can't be told
// (the Apps list unreadable, or partly): then the data question is still
// asked, warned, No by default.
function otherWindowsInstall(ownDir)
{
    if (systemInfo.kernelType !== "winnt")
        return "";
    // As the Apps list's entries are kept (they come from the same TargetDir).
    var own = String(ownDir || "").replace(/\\/g, "/").replace(/\/+$/, "").toLowerCase();
    var candidates = [
        installer.environmentVariable("ProgramFiles") + "/finterm",
        installer.environmentVariable("LOCALAPPDATA") + "/Programs/finterm"
    ].concat(registeredInstalls() || []);
    for (var i = 0; i < candidates.length; ++i) {
        var dir = String(candidates[i] || "").replace(/\\/g, "/").replace(/\/+$/, "");
        if (dir.toLowerCase() !== own && installer.fileExists(dir + "/FintermMaintenanceTool.exe"))
            return dir;
    }
    return registeredInstalls() === null || registeredPartial ? null : "";
}

// ---------------------------------------------------------------------------
// Uninstall: ask the user, then clean everything
// ---------------------------------------------------------------------------

function onUninstallationStarted()
{
    // Another finterm install on this machine shares the data: never offer
    // to remove it (an old Program Files copy being uninstalled after the
    // per-user one went in, or the reverse).
    var other = otherWindowsInstall(installer.value("TargetDir"));
    closeFinterm(!other); // "" or null: the data may go
    if (other) {
        console.log("[finterm] another installation (" + other + ") uses the same data — keeping it.");
        return;
    }
    // Can't tell whether another install shares the data: asked all the
    // same, warned, No by default.
    var unsure = other === null
        ? "Windows' list of installed apps could not be read in full, so another finterm install using this data " +
          "can't be ruled out — if there is one, it loses its data too.\n\n"
        : "";
    // What setup downloaded (Python, its packages, models — ~8 GB) goes with
    // the program: it is made again when finterm is installed again. Not
    // when an update removes the copy it replaces (FintermUpdate=true, from
    // the control script), and not while another install may use it.
    var updating = /^(1|true|yes)$/i.test(String(installer.value("FintermUpdate") || ""));
    var kept = updating ? "" : other !== "" ? "another finterm install may use them" : removeRuntime();
    console.log("[finterm] uninstallationStarted — prompting for user-data removal.");

    var answer = QMessageBox.question(
        "finterm.uninstall.data",
        "Also remove your data?",
        unsure + (kept.indexOf("partial") === 0
                      ? "finterm is being removed, with " + (kept.indexOf("partial-some:") === 0 ? "some" : "most") +
                        " of the Python tools it downloaded; " + kept.substring(kept.indexOf(":") + 1) +
                        (kept.indexOf(",") > 0 ? " could not be removed in full and stay" :
                                                 " could not be removed in full and stays") +
                        " in " + shown(dataRoot()) + "."
                  : kept ? "finterm is being removed. The Python tools it downloaded stay in " +
                           shown(dataRoot()) + " (" + kept + ")."
                         : "finterm is being removed, with the Python tools it downloaded.") +
        "\n\nAlso remove your data — " +
        "accounts, portfolios, watchlists, workspaces, settings and saved keys, in every profile? This can't be " +
        "undone.\n\nChoose 'No' to keep it for a future reinstall.",
        QMessageBox.Yes | QMessageBox.No,
        QMessageBox.No
    );

    if (answer === QMessageBox.Yes) {
        console.log("[finterm] User chose Yes — cleaning all user data.");
        try {
            cleanUserData();
        } catch (e) {
            console.log("[finterm] cleanUserData threw: " + e);
        }
    } else {
        console.log("[finterm] User chose No — keeping user data.");
    }
}

// A finterm still open would keep its own folder (Windows can't delete a
// running program) and the Python tools it runs. It is asked to quit as a
// whole (`finterm --quit`: every window saves, as the updater quits it), in
// every profile, then — one older than --quit — each window to close
// as its close button does, every half second; the removal waits for it (45 s: a finterm still starting hears
// nothing until its startup is done — about 10 s on a warm machine, measured 2026-11-29, longer on a first run;
// --quit keeps asking until it is taken and then exits), then for its Python helpers (10 s,
// only when the data may go: another install's keep running). Still open in
// the wizard: the user is asked to close it. Nothing is killed. No .NET type
// or method beyond strings: it works where PowerShell is restricted.
function closeFinterm(waitData)
{
    if (systemInfo.kernelType !== "winnt")
        return;
    var dir = toWin(installer.value("TargetDir"));
    var from = "function RunningFrom($r) { Get-Process -ErrorAction SilentlyContinue | Where-Object { $_.Path -and " +
               "$_.ProcessName -notlike 'FintermMaintenanceTool*' -and " +
               "$_.Path.ToLowerInvariant().StartsWith($r) } }; " +
               "$dir = " + psQuote(dir + "\\") + ".ToLowerInvariant(); " +
               "$data = " + psQuote(toWin(dataRoot()) + "\\") + ".ToLowerInvariant(); ";
    // --quit reaches one profile's finterm: each profile is its own single
    // instance (its own IPC key), and a bare --quit is the default profile's.
    // So it goes to every profile profiles.json lists. A finterm of another
    // profile was left to the close-button fallback alone, which closed
    // nothing on a GitHub runner: 45 s, then "something runs from" the data,
    // "finterm was still open after the uninstall" (2026-11-30). Names are
    // letters, digits, - and _ (ProfileManager::set_active): plain arguments.
    var exe = psQuote(dir + "\\finterm.exe");
    var command = from +
        "if (-not (RunningFrom $dir)) { exit 0 }; " + busyWindow("Closing finterm before removing it…") +
        "Start-Process -FilePath " + exe + " -ArgumentList '--quit' " +
        "-WindowStyle Hidden -ErrorAction SilentlyContinue; " +
        "$pf = " + psQuote(toWin(dataRoot()) + "\\profiles.json") + "; " +
        "if (Test-Path -LiteralPath $pf) { try { " +
        "foreach ($p in (Get-Content -Raw -LiteralPath $pf | ConvertFrom-Json).profiles) { " +
        "if ($p -match '^[\\w-]+$') { Start-Process -FilePath " + exe + " -ArgumentList ('--profile', $p, '--quit') " +
        "-WindowStyle Hidden -ErrorAction SilentlyContinue } } } catch { } }; " +
        // 45 s by the clock: each turn also scans the processes (0.3-1 s).
        "$end = (Get-Date).AddSeconds(45); " +
        "for ($i = 0; (Get-Date) -lt $end -and (RunningFrom $dir); $i++) { " +
        "if ($i -ge 10) { RunningFrom $dir | ForEach-Object { try { $null = $_.CloseMainWindow() } catch { } } }; " +
        "Start-Sleep -Milliseconds 500 }; " +
        "if (RunningFrom $dir) { exit 1 }; " +
        (waitData ? "for ($i = 0; $i -lt 20 -and (RunningFrom $data); $i++) { Start-Sleep -Milliseconds 500 }; " : "") +
        "exit 0";
    for (;;) {
        var r = powershell(command);
        if (r === null || r[1] === 0)
            return;
        console.log("[finterm] finterm is still running from " + installer.value("TargetDir"));
        if (installer.isCommandLineInstance())
            return;
        var answer = QMessageBox.warning("finterm.uninstall.running", "finterm is still open",
                                         "Close finterm, then choose Retry. With it open, its folder can't be " +
                                         "removed in full.",
                                         QMessageBox.Retry | QMessageBox.Ignore, QMessageBox.Retry);
        if (answer !== QMessageBox.Retry)
            return;
    }
}

// The data root's rebuildable folders (as core/setup/Install.cpp's
// runtime_folders(): keep the two lists the same).
var RUNTIME_FOLDERS = ["venv-numpy1", "venv-numpy2", "python", "uv", "uv-cache", "models", "runtime", "updates"];

// A path as the system writes it.
function shown(path)
{
    return systemInfo.kernelType === "winnt" ? toWin(path) : path;
}

function dataRoot()
{
    if (systemInfo.kernelType === "winnt")
        return installer.environmentVariable("LOCALAPPDATA") + "/finterm";
    if (systemInfo.kernelType === "darwin")
        return installer.environmentVariable("HOME") + "/Library/Application Support/finterm";
    return installer.environmentVariable("HOME") + "/.local/share/finterm";
}

// "" when they are gone; else why they stay.
function removeRuntime()
{
    var root = dataRoot();
    // Not while anything runs from it (finterm's Python daemon, say): a
    // running python.exe can't be deleted, and the rest would go from under
    // it — a half-removed venv. Kept then; a later uninstall or install
    // finds it whole.
    if (systemInfo.kernelType === "winnt") {
        var r = run(winTool("powershell.exe"), ["-NoProfile", "-ExecutionPolicy", "Bypass", "-Command",
            "$root = " + psQuote(toWin(root) + "\\") + "; " +
            "if (Get-Process -ErrorAction SilentlyContinue | Where-Object { $_.Path -and " +
            "$_.Path.StartsWith($root, [StringComparison]::OrdinalIgnoreCase) } | Select-Object -First 1) " +
            "{ exit 1 } else { exit 0 }"]);
        if (r === null || r[1] !== 0) {
            console.log("[finterm] " + (r === null ? "could not check what runs from " : "something runs from ") +
                        root + " — its Python tools are kept");
            return r === null ? "what runs from there could not be checked" : "something still runs from there";
        }
    }
    console.log("[finterm] removing the Python tools and downloads from " + root);
    var there = RUNTIME_FOLDERS.filter(function(name) { return installer.fileExists(root + "/" + name); });
    // First what says "ready" (the setup's sentinel, each venv's marker): a
    // removal that stops part-way then reads as not set up. A venv that is a
    // link or junction (a development tree's) keeps its own marker.
    var links = [];
    if (systemInfo.kernelType === "winnt") {
        var listed = cmdOn("dir /al /b", toWin(root));
        // Not listed: both treated as links (their markers stay).
        links = listed ? listed[0].split(/\r?\n/).map(function(l) { return l.trim().toLowerCase(); })
                       : ["venv-numpy1", "venv-numpy2"];
    }
    var ready = [".setup_complete", "venv-numpy1/.packages_installed", "venv-numpy2/.packages_installed"];
    for (var m = 0; m < ready.length; ++m) {
        var f = root + "/" + ready[m];
        var folder = ready[m].indexOf("/") > 0 ? ready[m].split("/")[0] : "";
        if (!installer.fileExists(f) || (folder && links.indexOf(folder) >= 0))
            continue;
        if (systemInfo.kernelType === "winnt")
            cmdOn("del /f /q", toWin(f));
        else if (!posixPathOk(f))
            continue;
        else if (folder)
            runAndLog("/bin/sh", ["-c", "[ -L \"$1\" ] || rm -f \"$1/.packages_installed\"", "sh", root + "/" + folder]);
        else
            runAndLog("/bin/rm", ["-f", f]);
    }
    for (var i = 0; i < RUNTIME_FOLDERS.length; ++i) {
        var dir = root + "/" + RUNTIME_FOLDERS[i];
        try {
            if (systemInfo.kernelType === "winnt")
                removeDirWindows(dir);
            else
                removeDirPosix(dir);
        } catch (e) {
            console.log("[finterm] could not remove " + dir + ": " + e);
        }
    }
    // (The removals say nothing when a file is held: what stayed is looked at.)
    var left = RUNTIME_FOLDERS.filter(function(name) { return installer.fileExists(root + "/" + name); });
    // (A folder still there may be mostly emptied: its ready marker is gone
    // either way, so finterm sets it up again.)
    if (left.length && left.length === there.length)
        return "none could be removed in full; finterm sets them up again when it is installed";
    return left.length ? (left.length * 2 > there.length ? "partial-some:" : "partial:") + left.join(", ") : "";
}

function onUninstallationFinished()
{
    console.log("[finterm] Uninstallation finished.");
    removeUpdaterLeftovers();
}

// ---------------------------------------------------------------------------
// The in-place updater (apply-update.ps1) keeps the previous version beside
// the install — <TargetDir>.previous — for a rollback, and an interrupted
// update can leave <TargetDir>.new / .ready / .failed / .previous.old (each
// possibly with a -yyyyMMddHHmmss suffix). They are program files, not the
// user's data: they go with the program, whatever the data answer was.
// Before this, an uninstall left a whole copy of finterm behind.
// ---------------------------------------------------------------------------

function updaterLeftoverPattern(name)
{
    // ("@" as \x40: IFW cuts "@...@" out of installer.execute's arguments.)
    return "^" + name.replace(/[.^$*+?()[\]{}|\\]/g, "\\$&").replace(/@/g, "\\x40") +
           "\\.(previous(\\.old)?|new|ready|failed)(-\\d{14})?$";
}

function removeUpdaterLeftovers()
{
    if (systemInfo.kernelType !== "winnt")
        return;
    var target = (installer.value("TargetDir") || "").replace(/\\/g, "/").replace(/\/+$/, "");
    var cut = target.lastIndexOf("/");
    if (cut <= 0)
        return;
    var parent = target.substring(0, cut);
    var name = target.substring(cut + 1);
    if (!name)
        return;
    runAndLog(winTool("powershell.exe"), [
        "-NoProfile", "-ExecutionPolicy", "Bypass", "-Command",
        "Get-ChildItem -LiteralPath " + psQuote(toWin(parent)) + " -Directory -ErrorAction SilentlyContinue | " +
        "Where-Object { $_.Name -match " + psQuote(updaterLeftoverPattern(name)) + " } | " +
        "Remove-Item -Recurse -Force -ErrorAction SilentlyContinue"
    ]);
}

// ---------------------------------------------------------------------------
// Data cleanup implementation — dispatches to per-platform routines
// ---------------------------------------------------------------------------

function cleanUserData()
{
    if (systemInfo.kernelType === "winnt") {
        cleanUserDataWindows();
    } else if (systemInfo.kernelType === "darwin") {
        cleanUserDataMac();
    } else {
        cleanUserDataLinux();
    }
}

// ---------- Windows ----------

function cleanUserDataWindows()
{
    var localAppData = installer.environmentVariable("LOCALAPPDATA");
    var appData      = installer.environmentVariable("APPDATA");
    var tempDir      = installer.environmentVariable("TEMP");

    // 1. Main data root (current, and an older build's not yet moved)
    removeDirWindows(localAppData + "/finterm");
    removeDirWindows(localAppData + "/com.fincept.terminal");
    // Start fresh's backups of the user's earlier data (finterm-backups).
    removeDirWindows(localAppData + "/finterm-backups");

    // 2. Legacy data roots
    removeDirWindows(localAppData + "/Fincept/FinceptTerminal");
    removeDirWindows(localAppData + "/FinceptTerminal");
    // Remove the Fincept/ parent if it's now empty
    removeDirIfEmptyWindows(localAppData + "/Fincept");

    // 3. Roaming QSettings (INI fallback, rare but possible)
    removeDirWindows(appData + "/Fincept/FinceptTerminal");
    removeDirIfEmptyWindows(appData + "/Fincept");

    // 4. Registry — QSettings default format on Windows
    runAndLog(winTool("reg.exe"), ["delete", "HKCU\\Software\\finterm", "/f"]);
    runAndLog(winTool("reg.exe"), ["delete", "HKCU\\Software\\Fincept\\FinceptTerminal", "/f"]);
    runAndLog(winTool("reg.exe"), ["delete", "HKCU\\Software\\Fincept\\FinceptTerminal-Secure", "/f"]);
    // Remove parent key last — only succeeds if no other Fincept apps remain.
    runAndLog(winTool("reg.exe"), ["delete", "HKCU\\Software\\Fincept", "/f"]);

    // 5. Windows Credential Manager entries: FinceptTerminal/*
    //    cmdkey has no wildcard delete. Enumerate via PowerShell and delete each.
    runAndLog(winTool("powershell.exe"), [
        "-NoProfile", "-ExecutionPolicy", "Bypass", "-Command",
        "$cmdkey = " + psQuote(winTool("cmdkey.exe")) + "; " +
        "$list = & $cmdkey /list 2>$null | Select-String -Pattern '(finterm|FinceptTerminal)/'; " +
        "foreach ($line in $list) { " +
        "  $target = ($line.ToString() -replace '^\\s*Target:\\s*','').Trim(); " +
        "  if ($target) { & $cmdkey /delete:$target | Out-Null } " +
        "}"
    ]);

    // 6. Temp files — single shell string so wildcards expand inside cmd.
    //    Covers: fincept_cell_*, fincept_arg_*, fincept_report_autosave.*,
    //            fincept_paste_*, fincept_chart_*, fincept_spark_*, UpdateService temp.
    cmdOn("del /q /f", toWin(tempDir) + "\\fincept_*");
    cmdOn("del /q /f", toWin(tempDir) + "\\fincept-boot.log");

    // 7. Screenshots saved under %USERPROFILE% by MainWindow "save screenshot"
    //    with the strict pattern fincept_YYYYMMDD_HHMMSS.png. Only match that
    //    exact shape so we don't delete unrelated user files.
    var userProfile = installer.environmentVariable("USERPROFILE");
    if (userProfile) {
        runAndLog(winTool("powershell.exe"), [
            "-NoProfile", "-ExecutionPolicy", "Bypass", "-Command",
            "Get-ChildItem -LiteralPath " + psQuote(toWin(userProfile)) + " -File " +
            "-Filter 'fincept_*.png' -ErrorAction SilentlyContinue | " +
            "Where-Object { $_.Name -match '^fincept_\\d{8}_\\d{6}\\.png$' } | " +
            "Remove-Item -Force -ErrorAction SilentlyContinue"
        ]);
    }
}

function removeDirWindows(pathFwd)
{
    if (!pathFwd) return;
    if (!installer.fileExists(pathFwd)) {
        console.log("[finterm] skip (not present): " + pathFwd);
        return;
    }
    var win = toWin(pathFwd);
    // cmdOn hands cmd the path in %FINTERM_P% (never as a quoted argument:
    // QProcess's \" escaping made every such rmdir fail); it never fails the
    // uninstall — what stays is said by the caller.
    cmdOn("rmdir /s /q", win);
}

function removeDirIfEmptyWindows(pathFwd)
{
    if (!pathFwd || !installer.fileExists(pathFwd)) return;
    var win = toWin(pathFwd);
    // `rmdir` without /s fails if the directory isn't empty — which is what we want.
    cmdOn("rmdir", win);
}

// cmd.exe's `verb` on one path, quoted; [stdout, code] as run() gives. A
// path with an "@" in it goes through PowerShell, which spells it [char]64
// (IFW would cut "@...@" out of a cmd argument).
// (Through PowerShell the path travels in an environment variable that cmd
// expands inside its quotes: handed over as an argument, PowerShell quotes it
// only when it has a space, and cmd would split it at , ; & ( ).)
function cmdOn(verb, winPath)
{
    // (/v:off: a "!" in a path is never expanded, whatever the registry says.)
    //
    // Every path goes that way. Given to cmd directly — one argument holding
    // `verb "path" 2>nul & exit /b 0` — it never worked: IFW's QProcess
    // quotes an argument with a quote in it and escapes the inner quotes as
    // \", which cmd does not read ("The filename, directory name, or volume
    // label syntax is incorrect", hidden by 2>nul and exit /b 0). Every
    // uninstall removed nothing — the Python tools, and the data on Yes —
    // and said "none could be removed in full" (measured 2026-11-29).
    var r = powershell("$env:FINTERM_P = " + psQuote(winPath) + "; & " + psQuote(winTool("cmd.exe")) + " /d /v:off /c " +
                       verb + " '\"%FINTERM_P%\"' 2>$null; exit 0");
    if (r !== null) // (run() said it when it didn't start; the exit is always 0)
        console.log("[finterm] ran cmd " + verb + " " + winPath);
    return r;
}

// ---------- macOS ----------

function cleanUserDataMac()
{
    var home = installer.environmentVariable("HOME");

    // 1. Main data root (current, and an older build's not yet moved)
    removeDirPosix(home + "/Library/Application Support/finterm");
    removeDirPosix(home + "/Library/Application Support/finterm-backups");
    removeDirPosix(home + "/Library/Application Support/com.fincept.terminal");
    runAndLog("/bin/bash", ["-c", "rm -f \"$HOME\"/Library/Preferences/com.finterm.*.plist; exit 0"]);

    // 2. Preferences / plist
    removeFilePosix(home + "/Library/Preferences/com.fincept.FinceptTerminal.plist");
    removeFilePosix(home + "/Library/Preferences/Fincept.FinceptTerminal.plist");
    removeFilePosix(home + "/Library/Preferences/Fincept.FinceptTerminal-Secure.plist");

    // 3. Caches (Qt/QSettings/logs occasionally land here)
    removeDirPosix(home + "/Library/Caches/io.github.yumima.finterm");
    removeDirPosix(home + "/Library/Caches/com.fincept.terminal");
    removeDirPosix(home + "/Library/Caches/Fincept");

    // 4. Saved application state
    removeDirPosix(home + "/Library/Saved Application State/io.github.yumima.finterm.savedState");
    removeDirPosix(home + "/Library/Saved Application State/com.fincept.terminal.savedState");

    // 5. Keychain: delete all entries under service "com.fincept.terminal".
    //    security(1) removes one entry per call — loop until it fails (no more).
    runAndLog("/bin/bash", ["-c",
        "while /usr/bin/security delete-generic-password -s 'finterm' >/dev/null 2>&1; do :; done; " +
        "while /usr/bin/security delete-generic-password -s 'com.fincept.terminal' >/dev/null 2>&1; do :; done; exit 0"
    ]);

    // 6. Temp files
    runAndLog("/bin/bash", ["-c",
        "rm -f /tmp/fincept_* /tmp/fincept-boot.log 2>/dev/null; " +
        "rm -f \"${TMPDIR:-/tmp}\"/fincept_* \"${TMPDIR:-/tmp}\"/fincept-boot.log 2>/dev/null; " +
        "exit 0"
    ]);

    // 7. Timestamped screenshots saved to $HOME by MainWindow save-screenshot
    //    Pattern: fincept_YYYYMMDD_HHMMSS.png — strict match to avoid collateral.
    if (posixPathOk(home)) runAndLog("/bin/bash", ["-c",
        "find \"" + shellEscape(home) + "\" -maxdepth 1 -type f " +
        "-regex '.*/fincept_[0-9]\\{8\\}_[0-9]\\{6\\}\\.png$' " +
        "-delete 2>/dev/null; exit 0"
    ]);
}

// ---------- Linux ----------

function cleanUserDataLinux()
{
    var home   = installer.environmentVariable("HOME");
    var xdgCfg = installer.environmentVariable("XDG_CONFIG_HOME");
    var xdgDat = installer.environmentVariable("XDG_DATA_HOME");
    var xdgCch = installer.environmentVariable("XDG_CACHE_HOME");

    if (!xdgCfg) xdgCfg = home + "/.config";
    if (!xdgDat) xdgDat = home + "/.local/share";
    if (!xdgCch) xdgCch = home + "/.cache";

    // 1. Main data root (respect XDG; current, and an older build's not yet moved)
    removeDirPosix(xdgDat + "/finterm");
    removeDirPosix(home   + "/.local/share/finterm");
    removeDirPosix(xdgDat + "/finterm-backups");
    removeDirPosix(xdgDat + "/com.fincept.terminal");
    removeDirPosix(home   + "/.local/share/com.fincept.terminal");

    // 2. QSettings .conf files
    removeDirPosix(xdgCfg + "/finterm");
    removeFilePosix(xdgCfg + "/Fincept/finterm.conf");
    removeFilePosix(xdgCfg + "/Fincept/finterm-Secure.conf");
    removeFilePosix(xdgCfg + "/Fincept/FinceptTerminal.conf");
    removeFilePosix(xdgCfg + "/Fincept/FinceptTerminal-Secure.conf");
    removeDirIfEmptyPosix(xdgCfg + "/Fincept");

    // 3. Cache dir (if the app used one)
    removeDirPosix(xdgCch + "/com.fincept.terminal");
    removeDirPosix(xdgCch + "/Fincept");

    // 4. Desktop entry (installed via CreateDesktopEntry at install time — IFW's
    //    own UNDO step removes it, but clean up any stale copies just in case).
    removeFilePosix(home + "/.local/share/applications/fincept-terminal.desktop");

    // 5. Temp files
    runAndLog("/bin/bash", ["-c",
        "rm -f /tmp/fincept_* /tmp/fincept-boot.log 2>/dev/null; " +
        "rm -f \"${TMPDIR:-/tmp}\"/fincept_* \"${TMPDIR:-/tmp}\"/fincept-boot.log 2>/dev/null; " +
        "exit 0"
    ]);

    // 6. Timestamped screenshots saved to $HOME by MainWindow save-screenshot
    if (posixPathOk(home)) runAndLog("/bin/bash", ["-c",
        "find \"" + shellEscape(home) + "\" -maxdepth 1 -type f " +
        "-regextype posix-extended " +
        "-regex '.*/fincept_[0-9]{8}_[0-9]{6}\\.png' " +
        "-delete 2>/dev/null; exit 0"
    ]);
}

// ---------- Unix helpers (mac + linux) ----------

function removeDirPosix(path)
{
    if (!path || !posixPathOk(path)) return;
    if (!installer.fileExists(path)) {
        console.log("[finterm] skip (not present): " + path);
        return;
    }
    // Use /bin/rm with -rf so missing paths never error. Shell-wrap so the
    // path string survives any unusual characters (spaces in $HOME, etc).
    runAndLog("/bin/bash", ["-c", "rm -rf \"" + shellEscape(path) + "\"; exit 0"]);
}

function removeFilePosix(path)
{
    if (!path || !posixPathOk(path)) return;
    if (!installer.fileExists(path)) {
        console.log("[finterm] skip (not present): " + path);
        return;
    }
    runAndLog("/bin/bash", ["-c", "rm -f \"" + shellEscape(path) + "\"; exit 0"]);
}

function removeDirIfEmptyPosix(path)
{
    if (!path || !posixPathOk(path) || !installer.fileExists(path)) return;
    // rmdir fails if non-empty; ignore.
    runAndLog("/bin/bash", ["-c", "rmdir \"" + shellEscape(path) + "\" 2>/dev/null; exit 0"]);
}

function shellEscape(s)
{
    // For a double-quoted shell string: \ " $ and ` escaped.
    return s.replace(/\\/g, "\\\\").replace(/"/g, "\\\"").replace(/\$/g, "\\$").replace(/`/g, "\\`");
}

// IFW cuts "@...@" — a pair — out of installer.execute's arguments: a path
// with two or more "@" would reach the shell cut, so it is not touched (said).
// One "@" (an SSSD/AD home, /home/jdoe@corp) passes as it is.
function posixPathOk(path)
{
    if (String(path).split("@").length < 3)
        return true;
    console.log("[finterm] not removed (two @ in the path): " + path);
    return false;
}

// ---------- Generic runner with logging ----------

function runAndLog(program, args)
{
    var r = run(program, args);
    if (r !== null)
        console.log("[finterm] ran " + program + " (exit=" + r[1] + ")");
}

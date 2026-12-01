// controlscript.qs — finterm's QtIFW control script (embedded in the
// installer: CPACK_IFW_PACKAGE_CONTROL_SCRIPT). Windows only: release.yml
// builds the installer there alone (Linux's AppImage and macOS's disk image
// install and uninstall with finterm itself, --install / --uninstall).
//
// What it does
//   - Installing over an installed finterm updates it: the installed copy
//     (and an older one in Program Files, 4.0.10 and before) is removed by its
//     own uninstaller, which keeps the user's data, then this one installs.
//   - Uninstalling, when this maintenance tool is what is started (`purge`,
//     or Settings › Apps before the installed finterm has started once): asks
//     about the user's data, then has finterm itself close every finterm and
//     remove what it set up (`finterm.exe --uninstall-support`), then IFW
//     removes the program.
//     Settings › Apps' Uninstall is otherwise finterm's own
//     (`finterm.exe --uninstall --ask`, core/setup/WindowsInstall.h): the
//     installed finterm names itself there when it starts, because this tool
//     is not part of a version — an in-place update carries it forward as it
//     was installed.
//
// When it does it (Qt IFW 4.7/4.8 source)
//   - The wizard: at `installationStarted`, on the Installing page. NOT from
//     the introduction page's callback: IFW calls that before it shows the
//     wizard (TabController::init: restart(), then setVisible()), so
//     everything done there — a lookup of seconds, a question, the whole
//     removal — happened with no installer window on screen (4.2.5 and
//     before: "the install window disappears, comes back"). The Welcome page
//     now shows at once, and the work runs where the user sees the wizard,
//     its progress text, and can move it.
//   - Its programs run through installer.performOperation("Execute"): on a
//     thread of IFW's while the wizard's event loop goes on (installer.execute
//     blocks the window: "Not Responding" after five seconds).
//   - The command line: when this script loads, for IFW checks the target
//     folder right after — and it loads for every command (install, search,
//     create-offline, …), not told which, so it removes nothing unless asked:
//     `setup.exe install UpdateExisting=true …` (a key=value argument IFW sets
//     as a value before this script loads). A custom folder is given the same
//     way, TargetDir=<folder>. Without UpdateExisting nothing is removed and
//     an installed finterm stops the install.
//   - An uninstaller removes itself after it exits, from %TEMP%\uninstall.vbs:
//     it deletes the maintenance tool, then the whole target folder
//     (RemoveTargetDir, on: CMakeLists.txt). Installing before that is done
//     would have new files deleted under it — so the update waits until the
//     folder is gone.
//   - Stopping: a refusal is recorded — FintermInstallRefused — and
//     installscript.qs's createOperations throws on it. IFW then says it (one
//     "Error" box with the reason), rolls back and ends on "Installation
//     aborted". Nothing here closes the wizard itself: closed from a script it
//     comes back, and says nothing.
//
// What is written down: every program this script runs appends a line to
// %TEMP%\finterm-setup.log (what, and how it ended) — IFW itself keeps a log
// only of an install that worked.

var updateDone = false;

function Controller()
{
    if (systemInfo.kernelType !== "winnt")
        return;
    // The maintenance tool (Settings › Apps' uninstall, or `purge`): this
    // script is the one it loads, never installscript.qs. Connected whatever
    // it was started for; IFW emits these only for a removal. The 1-arg form:
    // (thisObj, fn) silently does nothing on some of IFW's QJSEngines.
    if (!installer.isInstaller()) {
        installer.uninstallationStarted.connect(onUninstallationStarted);
        installer.uninstallationFinished.connect(onUninstallationFinished);
        return;
    }
    if (installer.isCommandLineInstance()) {
        if (/^(1|true|yes)$/i.test(String(installer.value("UpdateExisting") || "")))
            updateExisting();
        else
            refuseOverExisting();
        return;
    }
    // The wizard is Welcome → Ready → Installing → Finished ("Run finterm
    // now"): nothing to choose. One component (no selection); the AGPL asks
    // nothing of someone who only runs the program (no acceptance; the licence
    // is in the install folder and in About); one shortcut folder; and the
    // folder is the per-user one, or the one the installed copy is in (an
    // update — TargetDir= on the command line still chooses another).
    installer.setDefaultPageVisible(QInstaller.TargetDirectory, false);
    installer.setDefaultPageVisible(QInstaller.ComponentSelection, false);
    installer.setDefaultPageVisible(QInstaller.LicenseCheck, false);
    installer.setDefaultPageVisible(QInstaller.StartMenuSelection, false);
    // That page is what makes @StartMenuDir@ a full path (the user's Start
    // menu + the folder name) as it is left. Hidden, it stayed the bare name:
    // the shortcut went to "finterm/finterm.lnk", relative to wherever the
    // installer ran — "Error during installation process" (2026-11-29), or a
    // link outside the Start menu. As the command line has it: the per-user
    // Start menu's Programs folder (IFW's, else where Windows keeps it).
    var startMenu = String(installer.value("StartMenuDir") || "finterm");
    var appData = String(installer.environmentVariable("APPDATA") || "");
    var programs = String(installer.value("UserStartMenuProgramsPath") || "") ||
                   (appData ? appData + "/Microsoft/Windows/Start Menu/Programs" : "");
    if (!/[\\/]/.test(startMenu) && programs)
        installer.setValue("StartMenuDir", programs + "/" + startMenu);
    installer.installationStarted.connect(onInstallationStarted);
}

// The ready page stays: entering it, IFW works out what to install and
// checks the free space. It goes on by itself; with too little space IFW
// says so there and its button stays off.
Controller.prototype.ReadyForInstallationPageCallback = function()
{
    if (systemInfo.kernelType === "winnt" && installer.isInstaller() && !installer.isCommandLineInstance())
        gui.clickButton(buttons.NextButton);
};

// The wizard's install begins (the Installing page is up): the installed
// copy, if there is one, is updated first. IFW reads TargetDir and creates
// the component's operations only after this returns.
function onInstallationStarted()
{
    if (updateDone)
        return;
    updateExisting();
    if (!installer.value("FintermInstallRefused"))
        checkTargetFolder();
    say("");
}

// ---------------------------------------------------------------------------
// Running Windows' tools
// ---------------------------------------------------------------------------
// - By full path — never whatever PATH finds first: a broken PATH made every
//   call fail without a word, and a planted copy earlier on it would run.
// - No "@" in anything given to IFW: it replaces every "@<text>@" in the
//   arguments with the installer value of that name — empty for none — so
//   PowerShell's @(...) arrays were cut out of the commands (the Apps-list
//   lookup never ran, 4.2.4 and before). test_installscript.js checks.
// - One PowerShell per job, its script as the -Command argument (a file would
//   be read in the system's ANSI code page: a non-ASCII user name breaks).
//   What it has to say comes back through two small files in %TEMP%, ASCII
//   only — `Say <line>` and `Done <code>` in the script — not its exit code
//   and output: IFW's threaded Execute gives the script neither.
// ---------------------------------------------------------------------------

function winTool(name)
{
    var root = (installer.environmentVariable("SystemRoot") || installer.environmentVariable("windir") ||
                "C:\\Windows").replace(/[\\\/]+$/, "");
    return root + (name === "powershell.exe" ? "\\System32\\WindowsPowerShell\\v1.0\\" : "\\System32\\") + name;
}

function toWin(path)
{
    return String(path).replace(/\//g, "\\");
}

function psQuote(s)
{
    // An "@" as [char]64: IFW replaces "@...@" in the arguments, and a path
    // may hold two (a folder, a user name).
    var parts = String(s).replace(/'/g, "''").split("@");
    return parts.length === 1 ? "'" + parts[0] + "'" : "('" + parts.join("' + [char]64 + '") + "')";
}

function tempDir()
{
    return toWin(installer.environmentVariable("TEMP") || installer.environmentVariable("TMP") || "C:\\Windows\\Temp")
        .replace(/\\+$/, "");
}

function logPath()
{
    return tempDir() + "\\finterm-setup.log";
}

// Start `program` and wait for it: on IFW's thread under the wizard (its
// window stays live), directly on the command line (nothing to keep live).
function start(program, args)
{
    if (installer.isCommandLineInstance())
        installer.execute(program, args);
    else
        installer.performOperation("Execute", [program].concat(args));
}

// Run a PowerShell script (see above). [what it said, its Done code], or null
// when it did not start or did not reach a Done — a failure to report, never
// an answer. `what`: a few words for the log.
var runs = 0;
function ps(what, command)
{
    var base = tempDir() + "\\finterm-run-" + Date.now() + "-" + (++runs);
    var prologue =
        "$fo = " + psQuote(base + ".out") + "; $fc = " + psQuote(base + ".code") + "; $fl = " + psQuote(logPath()) + "; " +
        // (Earlier runs' files: read by now.)
        "Remove-Item -Path " + psQuote(tempDir() + "\\finterm-run-*") + " -Force -ErrorAction SilentlyContinue; " +
        "function Say($t) { Add-Content -LiteralPath $fo -Value ([string]$t) -Encoding Ascii }; " +
        "function Done($c) { " +
        "Add-Content -LiteralPath $fl -Value ((Get-Date -Format s) + ' ' + " + psQuote(what) + " + ': ' + [string][int]$c) " +
        "-Encoding UTF8 -ErrorAction SilentlyContinue; " +
        "Set-Content -LiteralPath $fc -Value ([string][int]$c) -Encoding Ascii; exit 0 }; ";
    start(winTool("powershell.exe"),
          ["-NoProfile", "-ExecutionPolicy", "Bypass", "-Command", prologue + command + "; Done 0"]);
    var code = String(installer.readFile(base + ".code", "UTF-8") || "").trim();
    if (!/^-?\d+$/.test(code)) {
        console.log("[finterm] " + what + ": PowerShell did not run, or did not finish");
        return null;
    }
    var out = installer.fileExists(base + ".out") ? String(installer.readFile(base + ".out", "UTF-8") || "") : "";
    console.log("[finterm] " + what + ": " + code);
    return [out, Number(code)];
}

// What is going on, on the Installing page (and in the log).
function say(text)
{
    if (text)
        console.log("[finterm] " + text);
    if (installer.isCommandLineInstance())
        return;
    try {
        var label = gui.findChild(gui.currentPageWidget(), "ProgressLabel");
        if (label)
            label.text = text;
    } catch (e) {
        // (No such label in this IFW: the page's own text stays.)
    }
}

// ---------------------------------------------------------------------------
// Finding installed copies
// ---------------------------------------------------------------------------

// What Windows' Apps list says this user has of finterm: IFW registers each
// install in HKCU with its InstallLocation (a folder chosen on the command
// line too) and DisplayVersion (kept current by the in-app updater), under
// the names finterm has had (io.github.yumima.finterm until 4.2.1). Escaped
// by PowerShell, so any characters survive. `registered`: [{dir, version}];
// `registeredUnsure`: the list could not be read in full (then what was read,
// and the usual folders, are what is known). Cmdlets, [uri] and [string] only
// (a restricted PowerShell allows them). Asked once.
// Not HKLM: a machine-wide install (before 4.1.0) is found at the fixed
// Program Files path only — one an administrator put elsewhere is not.
var registered, registeredUnsure = false;
function registeredInstalls()
{
    if (registered !== undefined)
        return registered;
    registered = [];
    var r = ps("the Apps list",
        "$r = 'HKCU:\\Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall'; " +
        "$root = Get-Item -LiteralPath $r -ErrorAction SilentlyContinue -ErrorVariable e0; " +
        "if (-not $root) { if (($e0 | Where-Object { -not ($_.FullyQualifiedErrorId -like 'PathNotFound*') } | " +
        "Measure-Object).Count) { Done 1 }; Done 0 }; " +
        "$keys = Get-ChildItem -LiteralPath $r -ErrorAction SilentlyContinue -ErrorVariable ev; " +
        "$bad = ($ev | Measure-Object).Count; " +
        "foreach ($key in $keys) { $k = $null; " +
        "try { $k = Get-ItemProperty -LiteralPath $key.PSPath -ErrorAction Stop } catch { $bad++ }; " +
        "if ($k -and $k.InstallLocation -and ('finterm', 'io.github.yumima.finterm') -contains $k.DisplayName) " +
        "{ Say ('L ' + [uri]::EscapeDataString([string]$k.InstallLocation) + ' ' + " +
        "[uri]::EscapeDataString([string]$k.DisplayVersion)) } }; " +
        "if ($bad -gt 0) { Done 2 }; Done 0");
    if (r === null || r[1] !== 0) {
        registeredUnsure = true;
        console.log("[finterm] the Apps list could not be read" + (r !== null && r[1] === 2 ? " in full" : ""));
    }
    var lines = r === null ? [] : r[0].split(/\r?\n/);
    for (var i = 0; i < lines.length; ++i) {
        var m = /^L (\S+) ?(\S*)$/.exec(lines[i].trim());
        if (!m)
            continue;
        try {
            registered.push({ dir: decodeURIComponent(m[1]).replace(/\\/g, "/").replace(/\/+$/, ""),
                              version: decodeURIComponent(m[2] || "") });
        } catch (e) {
            registeredUnsure = true;
            console.log("[finterm] an Apps entry could not be read: " + lines[i]);
        }
    }
    return registered;
}

// The per-user folder finterm installs into (CMakeLists.txt's
// CPACK_IFW_TARGET_DIRECTORY, spelled one way here).
function standardDir()
{
    return (installer.value("HomeDir") + "/AppData/Local/Programs/finterm").replace(/\\/g, "/");
}

// Where a finterm installation can be — the target folder, the per-user one,
// an old Program Files one, and any the Apps list has — each once, with
// forward slashes.
function installCandidates()
{
    var raw = [installer.value("TargetDir"), standardDir(), installer.environmentVariable("ProgramFiles") + "/finterm"]
        .concat(registeredInstalls().map(function(e) { return e.dir; }));
    var out = [], seen = {};
    for (var i = 0; i < raw.length; ++i) {
        var dir = String(raw[i] || "").replace(/\\/g, "/").replace(/\/+$/, "");
        if (dir && dir !== "/finterm" && !seen[dir.toLowerCase()]) {
            seen[dir.toLowerCase()] = true;
            out.push(dir);
        }
    }
    return out;
}

function inProgramFiles(dir)
{
    var pf = String(installer.environmentVariable("ProgramFiles") || "").replace(/\\/g, "/").toLowerCase();
    return pf.length > 0 && dir.toLowerCase().indexOf(pf + "/") === 0;
}

// Every finterm installation found. Program Files first: in use, nothing is
// touched yet; a per-user copy in use after it leaves a working finterm.
function existingInstalls()
{
    var found = installCandidates().filter(function(dir) {
        return installer.fileExists(dir + "/FintermMaintenanceTool.exe");
    });
    return found.filter(inProgramFiles).concat(found.filter(function(d) { return !inProgramFiles(d); }));
}

// The version the Apps list has for the copy in `dir`; "" when it has none.
function installedVersion(dir)
{
    var entries = registeredInstalls();
    for (var i = 0; i < entries.length; ++i)
        if (entries[i].dir.toLowerCase() === dir.toLowerCase())
            return entries[i].version;
    return "";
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

// ---------------------------------------------------------------------------
// Refusing
// ---------------------------------------------------------------------------

// Nothing installs: recorded, and installscript.qs's createOperations throws
// on it — IFW then says the reason (the wizard's "Error" box, the command
// line's error) and rolls back. The first reason stands.
function refuse(text)
{
    console.log("[finterm] refused: " + text);
    if (!installer.value("FintermInstallRefused"))
        installer.setValue("FintermInstallRefused", text + " (What the installer did: " + logPath() + ")");
}

function cannotCheck(what)
{
    refuse("The installer could not " + what + " (Windows PowerShell in " +
           toWin(installer.environmentVariable("SystemRoot") || "C:\\Windows") + " did not start or failed). " +
           "Nothing was installed.");
}

// The command line without UpdateExisting: nothing is removed, and nothing
// installs beside or over an installed finterm. Recorded — a search or
// create-offline loads this too; an install stops on it (createOperations:
// the reason is its error), unless IFW's own folder check stopped it first.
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

// The folder page is hidden, and with it IFW's question about a folder that
// already holds files: asked here. An uninstall removes the whole folder
// (RemoveTargetDir), so files that are not finterm's would go with it.
function checkTargetFolder()
{
    var dir = String(installer.value("TargetDir") || "");
    if (!dir || !installer.fileExists(dir))
        return;
    var r = ps("is the folder empty",
               "if (Get-ChildItem -LiteralPath " + psQuote(toWin(dir)) + " -Force -ErrorAction Stop | " +
               "Select-Object -First 1) { Done 1 }; Done 0");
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
               "; nothing was installed. Empty or rename it, then run this installer again.");
}

// ---------------------------------------------------------------------------
// The update: the installed copy removed by its own uninstaller
// ---------------------------------------------------------------------------

// A finterm still open keeps its own folder (Windows can't delete or rename a
// running program). With `canQuit` it is asked to quit as a whole
// (`finterm --quit`: every window saves, and a staged update is not put in
// place) — in every profile: each is its own single instance, and a bare
// --quit is the default profile's. Only a finterm known to have --quit
// (4.2.5 on): an older one takes any argument as "open a window", and starts
// a whole finterm for a profile that isn't running. Then — or at once,
// without --quit — each window is asked to close as its close button does.
// 45 s by the clock (a finterm still starting hears nothing until it is up).
// Nothing is killed. No .NET type or method beyond strings: it works where
// PowerShell is restricted. Profile names are letters, digits, - and _
// (ProfileManager::set_active): plain arguments.
// True when nothing runs from `dir` any more (or that could not be told).
function closeFinterm(dir, canQuit)
{
    var d = toWin(dir), exe = psQuote(d + "\\finterm.exe");
    var quit =
        "Start-Process -FilePath " + exe + " -ArgumentList '--quit' -WindowStyle Hidden -ErrorAction SilentlyContinue; " +
        "$pf = " + psQuote(toWin(dataRoot()) + "\\profiles.json") + "; " +
        "if (Test-Path -LiteralPath $pf) { try { " +
        "foreach ($p in (Get-Content -Raw -LiteralPath $pf | ConvertFrom-Json).profiles) { " +
        "if ($p -match '^[\\w-]+$') { Start-Process -FilePath " + exe + " -ArgumentList ('--profile', $p, '--quit') " +
        "-WindowStyle Hidden -ErrorAction SilentlyContinue } } } catch { } }; ";
    var r = ps("closing finterm in " + d,
       "function RunningFrom($r) { Get-Process -ErrorAction SilentlyContinue | Where-Object { $_.Path -and " +
       "$_.ProcessName -notlike 'FintermMaintenanceTool*' -and $_.Path.ToLowerInvariant().StartsWith($r) } }; " +
       "$dir = " + psQuote(d + "\\") + ".ToLowerInvariant(); " +
       "if (-not (RunningFrom $dir)) { Done 0 }; " + (canQuit ? quit : "") +
       "$end = (Get-Date).AddSeconds(45); " +
       "for ($i = 0; (Get-Date) -lt $end -and (RunningFrom $dir); $i++) { " +
       "if ($i -ge " + (canQuit ? 10 : 0) + ") { RunningFrom $dir | ForEach-Object { try { $null = $_.CloseMainWindow() } catch { } } }; " +
       "Start-Sleep -Milliseconds 500 }; " +
       "if (RunningFrom $dir) { Done 1 }; Done 0");
    return r === null || r[1] === 0;
}

// Remove the installation in `dir` by its own uninstaller — only if the folder
// can be removed now: Windows won't rename a folder something runs from
// (finterm, an uninstaller window left open — anyone's, elevated or not), so
// it is renamed aside and back first (ten seconds' grace for a program still
// closing; ten for the move back, which must not fail). One PowerShell
// script; for Program Files it runs elevated as a whole (the rename needs it
// too).
//
// Processes start through [Diagnostics.Process]::Start: it keeps the handle
// from the start (WaitForExit and ExitCode hold however fast the program
// ends), waits for that process only (Start-Process -Wait would also wait
// for the uninstaller's uninstall.vbs, unbounded — the folder wait after it
// is bounded), and a declined elevation prompt is its Win32Exception 1223.
// Without a window of its own: the uninstaller is a console program, and its
// console would open over the wizard for the whole removal.
// Codes, kept clear of the uninstaller's (IFW's 0..6):
var removeCodes = { purgeFailed: 101, inUse: 103, notBack: 104, toolNotStarted: 105, checkInTheWay: 106,
                    notPermitted: 107, notElevated: 109, restricted: 110 };

// PowerShell: start `file` with `args` (one string), `verb` ("" or "runas"),
// wait for it; $code = its exit code, or $failed = the start's Win32 error.
function psStart(file, args, verb)
{
    return "$code = $null; $failed = $null; try { $si = New-Object Diagnostics.ProcessStartInfo; " +
           "$si.FileName = " + file + "; $si.Arguments = " + args + "; $si.UseShellExecute = $true; " +
           "$si.WindowStyle = 'Hidden'; " + (verb ? "$si.Verb = '" + verb + "'; " : "") +
           "$pr = [Diagnostics.Process]::Start($si); $pr.WaitForExit(); $code = $pr.ExitCode } " +
           "catch [ComponentModel.Win32Exception] { $failed = $_.Exception.NativeErrorCode } " +
           "catch { $failed = -1 }; ";
}

function removeInstall(dir)
{
    var d = toWin(dir), tool = toWin(dir + "/FintermMaintenanceTool.exe"), c = removeCodes;
    var tryMove = function(from, to) {
        return "$ok = $false; for ($i = 0; $i -lt 40 -and -not $ok; $i++) { try { [IO.Directory]::Move(" +
               from + ", " + to + "); $ok = $true } catch { Start-Sleep -Milliseconds 250 } }; ";
    };
    // `end`: how the script says its result — Done here; exit in the elevated
    // PowerShell, whose exit code the one that started it passes on.
    var script = function(end) {
        // A PowerShell restricted by policy (Constrained Language) blocks the
        // .NET calls below: said as such, rather than as "in use".
        return "if ($ExecutionContext.SessionState.LanguageMode -ne 'FullLanguage') { " + end + " " + c.restricted + " }; " +
            "$d = " + psQuote(d) + "; $t = $d + '.finterm-check'; " +
            "if (Test-Path -LiteralPath $t) { " + end + " " + c.checkInTheWay + " }; " +
            tryMove("$d", "$t") + "if (-not $ok) { " + end + " " + c.inUse + " }; " +
            tryMove("$t", "$d") + "if (-not $ok) { " + end + " " + c.notBack + " }; " +
            // FintermUpdate=true: the uninstaller keeps the Python tools and
            // asks nothing (an update, not an uninstall).
            psStart(psQuote(tool), "'purge FintermUpdate=true --default-answer --confirm-command'", "") +
            "if ($failed -ne $null) { " + end + " " + c.toolNotStarted + " }; " +
            "if ($code -ne 0) { " + end + " " + c.purgeFailed + " }; " + end + " 0";
    };
    if (!inProgramFiles(dir))
        return ps("removing the installed copy in " + d, script("Done"));
    // Elevated: the old install was made by an administrator. The script has
    // no double quotes, so it travels as one -Command "…" argument.
    return ps("removing the installed copy in " + d + " (with Windows' permission)",
              "if ($ExecutionContext.SessionState.LanguageMode -ne 'FullLanguage') { Done " + c.restricted + " }; " +
              psStart(psQuote(winTool("powershell.exe")),
                      psQuote("-NoProfile -ExecutionPolicy Bypass -Command \"" + script("exit") + "\""), "runas") +
              "if ($failed -eq 1223) { Done " + c.notPermitted + " }; " +
              "if ($failed -ne $null) { Done " + c.notElevated + " }; Done $code");
}

// The update (the wizard, or the command line with UpdateExisting). Returns
// when this install may go ahead; anything else is refused. Not asked: the
// installer was started to install, the data is kept, and what it does is on
// the page.
function updateExisting()
{
    updateDone = true;
    say("Looking for an installed finterm…");
    var stranded = strandedCopy();
    if (stranded)
        return refuse(strandedText(stranded));
    var dirs = existingInstalls();
    if (dirs.length === 0)
        return;
    console.log("[finterm] existing installation(s): " + dirs.join(", "));
    // Never back to an older version without being asked to: the data a newer
    // finterm wrote is not what an older one reads.
    var mine = String(installer.value("ProductVersion") || "");
    for (var v = 0; v < dirs.length; ++v) {
        var theirs = installedVersion(dirs[v]);
        if (mine && theirs && installer.versionMatches(theirs, ">" + mine))
            return refuse("finterm " + theirs + ", newer than this installer's " + mine + ", is installed in " +
                          toWin(dirs[v]) + ". Nothing was changed. To go back to " + mine + ", uninstall finterm " +
                          "first (Settings > Apps), then run this installer again.");
    }
    for (var j = 0; j < dirs.length; ++j) {
        var dir = dirs[j], here = toWin(dir), c = removeCodes;
        var failed = function(why) { return refuse("The installed finterm in " + here + " " + why); };
        var byHand = ". Uninstall it from Settings > Apps (answer No when asked to remove your data — this " +
                     "version keeps it), then run this installer again.";
        say("Closing finterm…");
        var known = installedVersion(dir);
        closeFinterm(dir, !!known && installer.versionMatches(known, ">=4.2.5"));
        // Its maintenance tool already gone: its uninstaller is removing it
        // (one left open, closed meanwhile) — only wait for that.
        while (installer.fileExists(dir + "/FintermMaintenanceTool.exe")) {
            say("Removing the installed finterm (your data is kept)…"); // short: the page cuts a long line off
            var r = removeInstall(dir);
            if (r === null)
                return cannotCheck("remove the installed copy in " + here);
            var code = r[1];
            if (code === 0)
                break;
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
                return refuse(strandedText(dir));
            if (code === c.purgeFailed)
                return failed("could not be removed (its uninstaller failed)" + byHand);
            if (code !== c.inUse)
                return failed("could not be removed (error " + code + ")" + byHand);
            // In use: finterm, an uninstaller window left open, or another
            // program with a file of it open. The wizard asks; the command
            // line can't.
            var inUse = here + " is in use — finterm, a finterm uninstaller window, or another program has it " +
                        "open" + (inProgramFiles(dir) ? " (perhaps another user's)" : "") + " — or it can't be renamed.";
            if (installer.isCommandLineInstance() ||
                QMessageBox.warning("finterm.install.in_use", "finterm is in use",
                                    inUse + "\n\nClose it (every window), then choose Retry.",
                                    QMessageBox.Retry | QMessageBox.Cancel, QMessageBox.Retry) !== QMessageBox.Retry)
                return refuse(inUse + " Nothing was changed. Close it, then run this installer again.");
            // An uninstaller window just closed: its uninstall.vbs takes the
            // tool within a second or so, then the folder — waited for (five
            // seconds), rather than run into by the next try.
            ps("waiting for a closed uninstaller in " + here,
               "for ($i = 0; (Test-Path -LiteralPath " + psQuote(toWin(dir + "/FintermMaintenanceTool.exe")) +
               ") -and $i -lt 20; $i++) { Start-Sleep -Milliseconds 250 }");
        }
        // Until its uninstall.vbs has removed the folder: seconds, normally; a
        // minute at most — longer means a file is held open, and it is said.
        say("Finishing the removal of " + here + "…");
        var waited = ps("waiting for " + here + " to be removed",
                        "for ($i = 0; (Test-Path -LiteralPath " + psQuote(here) + ") -and $i -lt 240; $i++) " +
                        "{ Start-Sleep -Milliseconds 250 }");
        if (waited === null)
            return cannotCheck("wait for the installed copy's removal");
        if (installer.fileExists(dir))
            return refuse("The installed finterm was uninstalled, but its folder " + here + " is still there (a " +
                          "file in it may be open). Close what uses it, delete the folder, then run this installer " +
                          "again. Your data is kept — it is not in that folder.");
    }
    // Into the folder the installed copy was in — unless that was Program
    // Files (finterm installs per user now) or a folder was asked for
    // (TargetDir= differs from the default). TargetDir= naming the default
    // folder itself can't be told from no TargetDir= (IFW gives the script
    // the value only): to move a copy back there, uninstall it first.
    var asked = String(installer.value("TargetDir") || "").replace(/\\/g, "/").replace(/\/+$/, "");
    if (asked.toLowerCase() === standardDir().toLowerCase()) {
        var keep = dirs.filter(function(dir) { return !inProgramFiles(dir); })[0];
        if (keep && keep.toLowerCase() !== standardDir().toLowerCase()) {
            installer.setValue("TargetDir", keep);
            console.log("[finterm] installing into the folder it was in: " + keep);
        }
    }
    say("Installing finterm…");
}

// ===========================================================================
// Uninstall — the maintenance tool's (Settings › Apps, or `purge`)
// ===========================================================================
// The work is finterm's own (`finterm.exe --uninstall-support`, in
// app/SetupAssistant.cpp): every finterm closed, the Python tools it
// downloaded removed, and — on Yes — the user's data: the folder with every
// profile, its backups, the settings and the saved keys. Here, only the
// question and what is said. Why there: an in-place update carries this
// maintenance tool forward as it was installed, so what is written here stays
// that version for good; what finterm.exe does is the installed version's.

function dataRoot()
{
    return installer.environmentVariable("LOCALAPPDATA") + "/finterm";
}

// Another install's folder (it shares the data and the Python tools), "" for
// none — or null when that can't be told (the Apps list unreadable).
function otherInstall(ownDir)
{
    var own = String(ownDir || "").replace(/\\/g, "/").replace(/\/+$/, "").toLowerCase();
    var candidates = installCandidates();
    for (var i = 0; i < candidates.length; ++i)
        if (candidates[i].toLowerCase() !== own && installer.fileExists(candidates[i] + "/FintermMaintenanceTool.exe"))
            return candidates[i];
    return registeredUnsure ? null : "";
}

function onUninstallationStarted()
{
    var dir = String(installer.value("TargetDir") || ""), root = toWin(dataRoot());
    // An update removing the copy it replaces (FintermUpdate=true, from
    // removeInstall): finterm closed, everything else kept, nothing asked.
    var updating = /^(1|true|yes)$/i.test(String(installer.value("FintermUpdate") || ""));
    // Another finterm install on this machine shares the data and the tools
    // (an old Program Files copy beside the per-user one): they stay, and so
    // they do when that can't be ruled out — said then, for nothing else
    // tells the user that 8 GB and their data are still there.
    var other = updating ? "" : otherInstall(dir);
    var kept = updating || other !== "";
    if (other)
        console.log("[finterm] another installation (" + other + ") uses the same data — all of it is kept.");
    // Asked first: what follows takes a while, and the answer decides it.
    var removeData = false;
    if (!kept)
        removeData = QMessageBox.question(
            "finterm.uninstall.data", "Also remove your data?",
            "finterm is being removed, with the Python tools it downloaded (about 8 GB).\n\n" +
            "Also remove your data — accounts, portfolios, watchlists, workspaces, settings and saved keys, in " +
            "every profile? This can't be undone.\n\nChoose 'No' to keep it for a future reinstall.",
            QMessageBox.Yes | QMessageBox.No, QMessageBox.No) === QMessageBox.Yes;
    console.log("[finterm] uninstalling" + (updating ? " (an update: all kept)" : "") +
                (removeData ? " — the user's data too" : " — the user's data is kept"));

    // With all of it kept, only this install's own finterm is closed (another
    // install's keeps running). Else finterm does its own clean-up, which
    // closes every finterm first. Still open: the wizard asks, and tries again.
    var stayed;
    for (;;) {
        say(kept ? "Closing finterm…" : removeData ? "Closing finterm, removing its Python tools and your data…"
                                                   : "Closing finterm and removing its Python tools…");
        stayed = kept ? (closeFinterm(dir, true) ? [] : ["in-use"]) : ownCleanUp(dir, removeData);
        if (stayed === null || stayed.indexOf("in-use") < 0 || installer.isCommandLineInstance() ||
            QMessageBox.warning("finterm.uninstall.running", "finterm is still open",
                                "Close finterm (every window), then choose Retry. With it open, its folder" +
                                (kept ? "" : ", the Python tools and your data") + " can't be removed in full.",
                                QMessageBox.Retry | QMessageBox.Ignore, QMessageBox.Retry) !== QMessageBox.Retry)
            break;
    }
    console.log("[finterm] before the removal: " + (stayed === null ? "finterm's clean-up did not run"
                                                                     : stayed.join(", ") || "done"));
    var tools = "the Python tools finterm downloaded (about 8 GB)", told = "";
    if (other === null)
        told = "Windows' list of installed apps could not be read, so another finterm install using them can't be " +
               "ruled out: " + tools + " and your data are kept, in " + root + ". With no other finterm installed, " +
               "delete that folder to remove them.";
    else if (stayed === null)
        told = "finterm's own clean-up did not run (finterm.exe did not start, or Windows PowerShell did not). The " +
               "program is removed; " + tools + " and your data stay in " + root + ". Delete that folder to remove them.";
    else if (!kept && stayed.indexOf("in-use") >= 0)
        told = "A finterm was still open. The program is removed as far as Windows allows; " + tools +
               " and your data stay in " + root + ". Close finterm, then delete that folder to remove them.";
    else if (stayed.indexOf("runtime-stayed") >= 0)
        told = "Some of " + tools + " could not be removed (a file is open) and stay in " + root +
               (removeData ? ", with your data: it goes only once they have. Delete that folder to remove both."
                           : ". Delete its venv-, python and uv folders to remove them.");
    else if (stayed.indexOf("data-stayed") >= 0)
        told = "Some of your data could not be removed (a file is open, or the saved keys could not be cleared) " +
               "and stays in " + root + ". Delete that folder to remove it.";
    if (told) {
        console.log("[finterm] " + told);
        QMessageBox.information("finterm.uninstall.stayed", "finterm", told, QMessageBox.Ok);
    }
    say("Removing finterm…");
}

// finterm's own clean-up (see above), waited for. What it reports stayed —
// [] for nothing — or null when it did not run. Through PowerShell, which
// spells the paths (IFW would cut an "@...@" out of them) and waits for a
// program that has no console.
function ownCleanUp(dir, removeData)
{
    var report = tempDir() + "\\finterm-uninstall-" + Date.now() + ".txt";
    var r = ps("finterm's own clean-up" + (removeData ? " (with the data)" : ""),
               "$exe = " + psQuote(toWin(dir + "/finterm.exe")) + "; " +
               "if (-not (Test-Path -LiteralPath $exe)) { Done 1 }; " +
               // (Start-Process joins its arguments with spaces: the path is quoted here.)
               "Start-Process -FilePath $exe -Wait -ArgumentList ('--uninstall-support', " +
               (removeData ? "'--remove-data', " : "") + "'--report', ('\"' + " + psQuote(report) + " + '\"')); " +
               "if (-not (Test-Path -LiteralPath " + psQuote(report) + ")) { Done 1 }; " +
               "foreach ($l in (Get-Content -LiteralPath " + psQuote(report) + ")) { if ($l) { Say $l } }");
    if (r === null || r[1] !== 0)
        return null;
    return r[0].split(/\r?\n/).map(function(l) { return l.trim(); }).filter(function(l) { return l; });
}

function onUninstallationFinished()
{
    console.log("[finterm] Uninstallation finished.");
    removeUpdaterLeftovers();
}

// ---------------------------------------------------------------------------
// The in-place updater (apply-update.ps1) keeps the previous version beside
// the install — <TargetDir>.previous — for a rollback, and an interrupted
// update can leave <TargetDir>.new / .ready / .failed / .previous.old, and
// finterm's own uninstall <TargetDir>.removing (each possibly with a
// -yyyyMMddHHmmss suffix), and its recovery in the user's
// RunOnce key (it would move .previous back at the next sign-in). They are
// program files, not the user's data: they go with the program, whatever the
// data answer was.
// ---------------------------------------------------------------------------

function updaterLeftoverPattern(name)
{
    // ("@" as \x40: IFW cuts "@...@" out of the arguments.)
    return "^" + name.replace(/[.^$*+?()[\]{}|\\]/g, "\\$&").replace(/@/g, "\\x40") +
           "\\.(previous(\\.old)?|new|ready|failed|removing)(-\\d{14})?$";
}

function removeUpdaterLeftovers()
{
    var target = String(installer.value("TargetDir") || "").replace(/\\/g, "/").replace(/\/+$/, "");
    var cut = target.lastIndexOf("/");
    if (cut <= 0 || cut === target.length - 1)
        return;
    var parent = target.substring(0, cut), name = target.substring(cut + 1);
    ps("removing what the in-app updater kept beside " + toWin(target),
       "Remove-ItemProperty -Path 'HKCU:\\Software\\Microsoft\\Windows\\CurrentVersion\\RunOnce' -Name 'finterm-update' " +
       "-ErrorAction SilentlyContinue; " +
       "Remove-Item -Path " + psQuote(tempDir() + "\\finterm-uninstall-*.txt") + " -Force -ErrorAction SilentlyContinue; " +
       "Get-ChildItem -LiteralPath " + psQuote(toWin(parent)) + " -Directory -ErrorAction SilentlyContinue | " +
       "Where-Object { $_.Name -match " + psQuote(updaterLeftoverPattern(name)) + " } | " +
       "Remove-Item -Recurse -Force -ErrorAction SilentlyContinue");
}

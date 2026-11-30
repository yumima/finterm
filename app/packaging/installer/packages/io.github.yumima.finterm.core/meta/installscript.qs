// installscript.qs -- finterm QtIFW component script
//
// Handles:
//   - Platform shortcuts on install (Start Menu, Desktop, .desktop entry)
//   - Full user-data cleanup on uninstall (with user confirmation)
//
// Data locations cleaned on uninstall:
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
// Debug: run the maintenance tool with `-v` (or `--verbose`) to see console.log output.

// ---------------------------------------------------------------------------
// Component constructor: wire up lifecycle hooks
// ---------------------------------------------------------------------------

function Component()
{
    console.log("[finterm] Component() constructor — isInstaller=" +
                installer.isInstaller() +
                " isUninstaller=" + installer.isUninstaller() +
                " isUpdater=" + installer.isUpdater() +
                " isPackageManager=" + installer.isPackageManager());

    // Installing over an installed finterm (the update) is the control
    // script's (config/controlscript.qs): it runs before IFW's folder check.

    // Connect signals using the 1-arg form. The 2-arg form (thisObj, fn) is
    // not reliably supported by the QJSEngine that backs QtIFW component
    // scripts — connections silently no-op on some versions.
    if (installer.isUninstaller()) {
        installer.uninstallationStarted.connect(onUninstallationStarted);
        installer.uninstallationFinished.connect(onUninstallationFinished);
    }
}

// ---------------------------------------------------------------------------
// Install: create platform shortcuts
// ---------------------------------------------------------------------------

Component.prototype.createOperations = function()
{
    // The control script refused this install (an installed finterm not
    // updated, one in use, …): throwing here ends it — on the
    // command line its own interrupt does not (IFW resets the status).
    var refused = installer.value("FintermInstallRefused");
    if (refused)
        throw new Error(refused);

    // Always call base first so file extraction happens.
    component.createOperations();

    var targetDir = installer.value("TargetDir");

    if (systemInfo.kernelType === "winnt") {
        // Start Menu shortcut
        component.addOperation("CreateShortcut",
            targetDir + "/finterm.exe",
            "@StartMenuDir@/finterm.lnk",
            "workingDirectory=" + targetDir,
            "iconPath=" + targetDir + "/finterm.exe",
            "iconId=0",
            "description=Local-first Financial Research Terminal");

        // Desktop shortcut
        component.addOperation("CreateShortcut",
            targetDir + "/finterm.exe",
            "@DesktopDir@/finterm.lnk",
            "workingDirectory=" + targetDir,
            "iconPath=" + targetDir + "/finterm.exe",
            "iconId=0",
            "description=Local-first Financial Research Terminal");
    }

    if (systemInfo.kernelType === "linux") {
        component.addOperation("CreateDesktopEntry",
            "@HomeDir@/.local/share/applications/finterm.desktop",
            "Version=1.0\n" +
            "Type=Application\n" +
            "Name=finterm\n" +
            "GenericName=Financial Research Terminal\n" +
            "Comment=Local-first financial research terminal\n" +
            "Exec=" + targetDir + "/bin/finterm.bin %U\n" +
            "Icon=" + targetDir + "/share/icons/hicolor/256x256/apps/finterm.png\n" +
            "Terminal=false\n" +
            "StartupWMClass=finterm\n" +
            "StartupNotify=true\n" +
            "Categories=Finance;Office;Science;\n" +
            "Keywords=finance;trading;stocks;crypto;portfolio;AI;analytics;markets;\n"
        );
    }
    // macOS: .app bundle is self-contained, no shortcuts needed
};

// ---------------------------------------------------------------------------
// Windows' own tools, by full path — never whatever PATH finds first: a
// broken PATH made every call fail without a word (a data removal that
// removed nothing), and a planted copy earlier on it would run instead.
// (Kept identical in config/controlscript.qs; test_installscript.js checks.)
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


// A finterm still open would keep its own folder (Windows can't delete a
// running program) and the Python tools it runs. It is asked to quit as a
// whole (`finterm --quit`: every window saves, as the updater quits it),
// then — one of another profile, or older than --quit — each window to close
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
    var command = from +
        "if (-not (RunningFrom $dir)) { exit 0 }; " + busyWindow("Closing finterm before removing it…") +
        "Start-Process -FilePath " + psQuote(dir + "\\finterm.exe") + " -ArgumentList '--quit' " +
        "-WindowStyle Hidden -ErrorAction SilentlyContinue; " +
        "for ($i = 0; $i -lt 90 -and (RunningFrom $dir); $i++) { " +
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
    // Quote the path inside a single shell string so spaces in the path
    // survive argv splitting. `exit /b 0` ensures we never surface an error.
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
    var r = String(winPath).indexOf("@") < 0
        ? run(winTool("cmd.exe"), ["/d", "/v:off", "/c", verb + " \"" + winPath + "\" 2>nul & exit /b 0"])
        : powershell("$env:FINTERM_P = " + psQuote(winPath) + "; & " + psQuote(winTool("cmd.exe")) + " /d /v:off /c " +
                     verb + " '\"%FINTERM_P%\"' 2>$null; exit 0");
    if (r !== null) // (run() said it when it didn't start; the exit is always 0)
        console.log("[finterm] ran cmd " + verb + " " + winPath);
    return r;
}

function toWin(path)
{
    return String(path).replace(/\//g, "\\");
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

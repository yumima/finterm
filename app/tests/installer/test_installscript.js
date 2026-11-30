// tests/installer/test_installscript.js — the Windows rules of finterm's QtIFW
// scripts, run with IFW's objects stubbed:
//   - controlscript.qs: installing over an installed finterm (its own folder,
//     an old Program Files one, or one in a folder of its own that Windows'
//     Apps list knows) updates it — the old one is removed by its
//     own uninstaller (elevated for Program Files) and the installer waits
//     until its folder is gone; declined, failed or unverifiable, nothing
//     installs (createOperations throws on the recorded refusal). The GUI from
//     the introduction page; the command line only with UpdateExisting=true —
//     without it, nothing is removed and an installed finterm stops the install.
//   - controlscript.qs, in the maintenance tool: an uninstall (the control
//     script's — IFW's maintenance tool never loads installscript.qs) closes
//     a running finterm, offers to remove the user's data only when no other
//     install shares it — warned, No by default, when that can't be told (the
//     Apps list unreadable) — and removes it only on Yes.
//   - installscript.qs: the install's operations, and no uninstall hooks.
//   - The Apps lookup's PowerShell is checked by its structure here (its
//     failure branches need a registry to run); the Windows release job runs
//     it for real, in its usual case. Every PowerShell script parses in
//     Windows PowerShell 5.1 (Windows only).
//   - both: Windows' tools only by full path (the stub starts nothing else,
//     as a broken PATH wouldn't).
// Usage: node test_installscript.js <installscript.qs> <controlscript.qs>
const fs = require("fs"), vm = require("vm");
const componentSource = fs.readFileSync(process.argv[2], "utf8");
const controlSource = fs.readFileSync(process.argv[3], "utf8");
let failures = 0;
const withAt = []; // commands given to installer.execute holding "@" (IFW substitutes @...@)
const psScripts = new Set(); // every PowerShell -Command script the scripts run
function check(name, ok) { console.log((ok ? "ok   - " : "FAIL - ") + name); if (!ok) ++failures; }

const PF = "C:/Program Files/finterm", PU = "C:/Users/u/AppData/Local/Programs/finterm";
const norm = p => String(p).replace(/\\/g, "/").replace(/\/+$/, "");

// o: installs (folders with a maintenance tool), kernel, cli, update
// (UpdateExisting=true), answerYes, inUse (folders something runs from: the
// rename test fails), closedOnAsk (closed when the user is asked), vbsOnAsk
// (an uninstaller left open, closed when asked: its tool goes at once, its
// folder during the wait), purgeFails, removeCode (what the removal script
// exits with instead: its own codes), stranded (folders whose copy an
// interrupted update left at <folder>.finterm-check), folderStays,
// registered (InstallLocation values in the Apps list), appsFails,
// toolsBroken, uninstall.
function stubs(o) {
    const seen = { hiddenPages: [], clicked: [], informed: [], questions: [], texts: [], purgedDirs: [], operations: 0, critical: [], warned: 0, asked: 0, rejected: 0, interrupted: 0, commands: [], unstarted: 0, hooks: {} };
    const hook = n => ({ connect: f => { seen.hooks[n] = f; } });
    const env = Object.assign({ SystemRoot: "C:\\Windows", ProgramFiles: "C:\\Program Files",
                                LOCALAPPDATA: "C:\\Users\\u\\AppData\\Local", APPDATA: "C:\\a", TEMP: "C:\\t",
                                USERPROFILE: "C:\\Users\\u" }, o.env || {});
    let installs = (o.installs || []).slice(), folders = installs.concat(o.targetHasFiles ? [norm(o.target || PU)] : []);
    const values = { TargetDir: o.target || PU, ProductVersion: "4.2.3", HomeDir: "C:\\Users\\u" };
    if (o.update) values.UpdateExisting = "true";
    if (o.fintermUpdate) values.FintermUpdate = "true";
    let inUse = (o.inUse || []).slice(), vbs = [], stranded = (o.stranded || []).slice(), removedDirs = [];
    const inLine = (line, d) => norm(line).toLowerCase().includes(d.toLowerCase());
    const objects = {
        console: { log() {} },
        systemInfo: { kernelType: o.kernel || "winnt" },
        installer: {
            isInstaller: () => !o.uninstall, isUninstaller: () => !!o.uninstall, isUpdater: () => false,
            isPackageManager: () => false, isCommandLineInstance: () => !!o.cli,
            setDefaultPageVisible: (page, visible) => { if (!visible) seen.hiddenPages.push(page); },
            value: k => values[k] || "", setValue: (k, v) => { values[k] = v; },
            environmentVariable: n => env[n] || "",
            fileExists: p => {
                const q = norm(p);
                const ci = (a, b) => a.toLowerCase() === b.toLowerCase(); // Windows: case-insensitive
                return installs.some(d => ci(q, d + "/FintermMaintenanceTool.exe")) || folders.some(d => ci(q, d)) ||
                       stranded.some(d => ci(q, d + ".finterm-check/FintermMaintenanceTool.exe")) ||
                       /AppData\/Local\/finterm$/i.test(q) ||
                       (!!o.runtimeThere && /AppData\/Local\/finterm\/.+$/i.test(q) &&
                        !removedDirs.some(d => (q.toLowerCase() + "/").startsWith(d.toLowerCase() + "/")));
            },
            interrupt: () => { ++seen.interrupted; },
            execute: (p, a) => {
                const line = p + " " + (a || []).join(" ");
                seen.commands.push(line);
                const ci = (a || []).findIndex(x => /^-(Command|c)$/i.test(String(x)));
                if (/powershell(\.exe)?$/i.test(p) && ci >= 0 && ci + 1 < a.length) psScripts.add(String(a[ci + 1]));
                if ((a || []).some(x => String(x).includes("@"))) withAt.push(line.slice(0, 120));
                // cmdOn hands cmd the path in %FINTERM_P% (set through PowerShell).
                const viaEnv = /FINTERM_P = '((?:[^']|'')+)'.*rmdir \/s \/q/.exec(line);
                const rd = viaEnv ? [viaEnv[0], viaEnv[1].replace(/''/g, "'")] : /rmdir \/s \/q "([^"]+)"/.exec(line);
                if (rd && !(o.held || []).some(h => norm(rd[1]).endsWith("/" + h))) removedDirs.push(norm(rd[1]));
                // Only what a broken PATH can't touch starts: Windows' tools by
                // full path, and the installed copy's own uninstaller.
                const win = /^C:\\Windows\\System32\\/i.test(p), own = /FintermMaintenanceTool\.exe$/i.test(p);
                if (!(win || own) || (win && o.toolsBroken)) { ++seen.unstarted; return []; }
                // The rename test, then the uninstaller (one script; elevated
                // through RunAs for Program Files): its tool goes, then — its
                // uninstall.vbs — the folder.
                // The Apps list, as PowerShell prints it: each location escaped.
                if (/CurrentVersion\\Uninstall/.test(line))
                    return o.appsFails ? ["UNREADABLE", 1]
                                       : [(o.registered || []).map(d => "L " + encodeURIComponent(d.replace(/\//g, "\\")))
                                              .concat(o.appsPartial ? ["PARTIAL"] : []).join("\r\n"), 0];
                if (/IO\.Directory\]::Move/.test(line) && inUse.some(d => inLine(line, d))) return ["", 103];
                if (/IO\.Directory\]::Move/.test(line) && o.removeCode) {
                    if (o.removeCode === 104) { // moved aside, not back
                        const aside = installs.filter(d => inLine(line, d));
                        installs = installs.filter(d => !aside.includes(d));
                        stranded.push(...aside);
                    }
                    return ["", o.removeCode];
                }
                if (/Test-Path/.test(line) && !/Directory\]::Move/.test(line)) { // a wait: for a folder, or a tool
                    if (!/FintermMaintenanceTool\.exe/.test(line)) folders = folders.filter(d => !vbs.includes(d));
                    return ["", 0];
                }
                if (/Get-ChildItem -LiteralPath/.test(line)) return ["", o.targetHasFiles ? 1 : 0];
                if (/dir \/al \/b/.test(line)) return [(o.linkedVenvs || []).join("\r\n"), 0];
                if (/Get-Process/.test(line) && /StartsWith\(\$root/.test(line)) return ["", o.runtimeInUse ? 1 : 0];
                if (/purge/.test(line) && o.purgeFails) return ["", 101];
                if (/purge/.test(line)) {
                    const gone = installs.filter(d => norm(line).includes(d));
                    seen.purgedDirs.push(...gone);
                    installs = installs.filter(d => !gone.includes(d));
                    if (!o.folderStays) folders = folders.filter(d => !gone.includes(d));
                }
                return ["", 0];
            },
            uninstallationStarted: hook("uninstall"), uninstallationFinished: hook("uninstalled"),
        },
        gui: { rejectWithoutPrompt: () => { ++seen.rejected; }, clickButton: b => { seen.clicked.push(b); } },
        buttons: { NextButton: "next", CommitButton: "commit", FinishButton: "finish" },
        QInstaller: { Introduction: 0, TargetDirectory: 1, ComponentSelection: 2, LicenseCheck: 3, StartMenuSelection: 4,
                      ReadyForInstallation: 5, PerformInstallation: 6, InstallationFinished: 7 },
        component: { createOperations: () => { ++seen.operations; }, addOperation() {} },
        QMessageBox: { Yes: 1, No: 2, Ok: 4, critical: (id, title, text) => { seen.critical.push(id); seen.texts.push(String(text)); },
                       warning: () => {
                           ++seen.warned;
                           if (o.closedOnAsk) inUse = [];
                           if (o.vbsOnAsk) { vbs = inUse.slice(); installs = installs.filter(d => !vbs.includes(d)); inUse = []; }
                       },
                       information: (id, title, text) => { seen.informed.push(id); seen.texts.push(String(text)); },
                       question: (id, title, text) => { ++seen.asked; seen.questions.push(String(text)); return o.answerYes ? 1 : 2; } },
    };
    // IFW gives each script its own engine; they share the installer (and
    // its values).
    const engine = () => vm.createContext(Object.assign({}, objects));
    return { ctx: engine(), engine, seen, left: () => installs, values };
}

// The installer starting: the control script, as IFW runs it.
// Then, unless the wizard was closed, the install itself (createOperations).
function install(o) {
    const { ctx, engine, seen, left, values } = stubs(o);
    vm.runInContext(controlSource, ctx);
    const c = vm.runInContext("new Controller()", ctx);
    if (!o.cli && typeof c.IntroductionPageCallback === "function") {
        c.IntroductionPageCallback();
        c.IntroductionPageCallback(); // shown again (Back): asked once
    }
    seen.left = left();
    // IFW's own check next (installationAllowedToDirectory): a target folder
    // holding a maintenance tool is refused before any component script.
    seen.ifwRefused = !seen.rejected && seen.left.includes(norm(values.TargetDir));
    if (!seen.rejected && !seen.ifwRefused) {
        const comp = engine();
        vm.runInContext(componentSource, comp);
        try { vm.runInContext("new Component()", comp).createOperations(); } catch (e) { seen.threw = String(e); }
    }
    seen.installed = seen.operations === 1;
    seen.refused = !!values.FintermInstallRefused;
    // Stopped: nothing installed, and refused — by the control script, or by
    // IFW over the folder it left.
    seen.stopped = !seen.installed && (seen.refused || seen.ifwRefused);
    return seen;
}

// The maintenance tool uninstalling: it loads the control script, never the
// component script (no "[finterm] Component()" in its verbose log), so the
// uninstall is the control script's Controller() and the hooks it connects.
function uninstall(o) {
    const { ctx, seen } = stubs(Object.assign({ uninstall: true }, o));
    vm.runInContext(controlSource, ctx);
    vm.runInContext("new Controller()", ctx);
    seen.hooks.uninstall();
    return seen;
}

// Removed by its uninstaller, run as `purge FintermUpdate=true --default-answer --confirm-command`.
const purged = (s, dir) => s.purgedDirs.includes(dir) &&
    s.commands.some(c => /purge FintermUpdate=true --default-answer --confirm-command/.test(c) && norm(c).includes(dir));
const fullPaths = s => s.unstarted === 0 &&
    s.commands.every(c => /^C:\\Windows\\System32\\|FintermMaintenanceTool\.exe /i.test(c));

for (const cli of [false, true]) {
    const how = cli ? "command line (UpdateExisting)" : "GUI";
    const install1 = o => install(Object.assign({ cli, update: cli }, o));
    let s = install1({ installs: [PU], answerYes: true });
    check(how + ": over its own install, Yes: removed by its uninstaller, then goes ahead",
          s.asked === 1 && purged(s, PU) && s.left.length === 0 && s.installed && s.critical.length === 0);
    check(how + ": every Windows tool by full path", fullPaths(s));
    s = install1({ installs: [PF], answerYes: true });
    check(how + ": over Program Files: removed elevated, then goes ahead",
          purged(s, PF) && s.commands.some(c => /runas/i.test(c)) && s.installed);
    s = install1({ installs: [PU, PF], answerYes: true });
    check(how + ": per-user and Program Files: both removed, asked once",
          s.asked === 1 && purged(s, PU) && purged(s, PF) && s.installed);
    s = install1({ installs: [PU], answerYes: false });
    check(how + ": No: stopped, nothing removed", s.stopped && s.refused && !purged(s, PU) && s.left.length === 1);
    s = install1({ installs: [PF], answerYes: true, purgeFails: true });
    check(how + ": the uninstaller fails: told, stopped, no wait",
          s.critical.includes("finterm.install.update_failed") && s.stopped && s.refused &&
          !s.commands.some(c => /Test-Path/.test(c) && !/Directory\]::Move|CurrentVersion\\Uninstall/.test(c)));
    s = install1({ installs: [PU], answerYes: true, folderStays: true });
    check(how + ": uninstalled but its folder stays: told, stopped (nothing installs under its uninstall.vbs)",
          s.critical.includes("finterm.install.update_incomplete") && s.stopped && s.refused);
    s = install1({ installs: [PU], answerYes: true, toolsBroken: true });
    check(how + ": a Windows tool won't start: told it can't check, stopped, nothing removed",
          s.critical.includes("finterm.install.cannot_check") && s.stopped && s.refused && !purged(s, PU));
    s = install1({ installs: [PU], answerYes: true, inUse: [PU] });
    check(how + ": something runs from it: told, stopped, nothing removed",
          s.critical.includes("finterm.install.in_use") && s.stopped && s.refused && !purged(s, PU) &&
          s.warned === (cli ? 0 : 2));
    if (!cli) {
        s = install1({ installs: [PU], answerYes: true, inUse: [PU], closedOnAsk: true });
        check(how + ": in use, closed when asked: removed, then goes ahead", s.warned === 1 && purged(s, PU) && s.installed);
        const moves = s.commands.filter(c => /Directory\]::Move/.test(c)).map(c => (c.match(/\$i -lt (\d+)/) || [])[1]);
        check(how + ": two seconds' grace at the first try, ten when tried again", moves[0] === "8" && moves[1] === "40");
        s = install1({ installs: [PU], answerYes: true, inUse: [PU], vbsOnAsk: true });
        check(how + ": an uninstaller left open, closed when asked: not purged again, its folder waited for, goes ahead",
              s.warned === 1 && !purged(s, PU) && s.installed &&
              s.commands.some(c => /Test-Path/.test(c) && !/Directory\]::Move|FintermMaintenanceTool/.test(c)));
    }
    for (const [where, code, says] of [
            [PF, 104, /left finterm in .*finterm-check\. Rename it back.*as an administrator/],
            [PU, 104, /left finterm in .*finterm-check\. Rename it back/], [PU, 105, /uninstaller did not start/],
            [PU, 106, /finterm-check.*in the way/], [PF, 107, /permission was not given/],
            [PF, 108, /error 108/], [PF, 109, /could not be run with Windows' permission/], [PU, 1, /error 1\)/],
            [PU, 110, /PowerShell is restricted/], [PF, 110, /PowerShell is restricted/]]) {
        s = install1({ installs: [where], answerYes: true, removeCode: code });
        check(how + ": the removal script's " + code + (where === PF ? " (Program Files)" : "") +
              ": said as such, stopped, nothing removed",
              s.critical.includes("finterm.install.update_failed") && s.stopped && !purged(s, where) &&
              says.test(s.texts.join(" ")));
    }
    s = install1({ installs: [PF], answerYes: true });
    const elevated = s.commands.find(c => /runas/i.test(c)) || "";
    check(how + ": restricted PowerShell checked before the elevation wrapper's own .NET calls",
          (c => c.startsWith("if ($ExecutionContext.SessionState.LanguageMode -ne 'FullLanguage') { exit 110 }; ") &&
                c.indexOf("exit 110") < c.indexOf("New-Object Diagnostics.ProcessStartInfo"))
              (elevated.replace(/^\S+ -NoProfile -ExecutionPolicy Bypass -Command /, "")));
    s = install1({ installs: [PU], answerYes: true });
    const removal = s.commands.find(c => /Directory\]::Move/.test(c)) || "";
    check(how + ": the per-user removal script: leftover check, the uninstaller waited for itself, a start failure caught",
          /Test-Path -LiteralPath \$t\) \{ exit 106/.test(removal) && /Process\]::Start\(\$si\); \$pr\.WaitForExit\(\)/.test(removal) &&
          // never waited for through Start-Process -Wait (it would wait for the uninstall.vbs too)
          !/Start-Process[^;]*-Wait/.test(removal) && /if \(\$failed -ne \$null\) \{ exit 105/.test(removal));
    s = install1({ installs: [], answerYes: true, stranded: [PU] });
    check(how + ": a copy stranded at .finterm-check: told to rename it back, nothing installed",
          s.stopped && /Rename it back/.test(s.texts.join(" ")));
    s = install1({ installs: [PU], answerYes: true, stranded: [PU] });
    check(how + ": stranded, and installed there again since: told to delete the old copy, nothing removed",
          s.stopped && !purged(s, PU) && /old copy.*Delete it/.test(s.texts.join(" ")));
    s = install1({ installs: [PU, PF], answerYes: true, inUse: [PF] });
    check(how + ": Program Files in use beside a per-user copy: stopped before the per-user one is touched",
          s.stopped && !purged(s, PU) && !purged(s, PF));
    s = install1({ installs: [PF], answerYes: true, inUse: [PF] });
    check(how + ": Program Files in use: the rename test runs elevated with the purge, nothing removed",
          s.critical.includes("finterm.install.in_use") && !purged(s, PF) &&
          s.commands.some(c => /runas/i.test(c) && /IO\.Directory\]::Move/.test(c)));
    s = install1({ installs: [] });
    check(how + ": first install: goes ahead, nothing asked", s.installed && s.asked === 0 && s.critical.length === 0);
}
// The command line without UpdateExisting (any command — install, search,
// create-offline — loads the control script): nothing is removed.
let c0 = install({ cli: true, installs: [PU], answerYes: true });
check("command line, no UpdateExisting, over an install: nothing removed, IFW refuses the folder",
      !purged(c0, PU) && c0.ifwRefused && !c0.installed && c0.asked === 0);
c0 = install({ cli: true, installs: [PF], answerYes: true });
check("command line, no UpdateExisting, Program Files copy: nothing installs beside it, says how",
      !purged(c0, PF) && c0.stopped && !c0.ifwRefused && /UpdateExisting=true/.test(c0.threw || ""));
c0 = install({ cli: true, installs: [] });
check("command line, no UpdateExisting, first install: goes ahead", c0.installed && !c0.refused);
c0 = install({ cli: true, update: true, installs: ["D:/finterm"], target: "D:/finterm", answerYes: true });
check("command line, a custom folder given as TargetDir=: updated there", purged(c0, "D:/finterm") && c0.installed);
c0 = install({ cli: true, update: true, installs: [PU], answerYes: true });
check("command line: ten seconds' grace (it can't ask)",
      ((c0.commands.find(c => /Directory\]::Move/.test(c)) || "").match(/\$i -lt (\d+)/) || [])[1] === "40");
c0 = install({ cli: true, installs: [], stranded: [PU] });
check("command line, no UpdateExisting, a stranded copy: the install stops, says so",
      c0.stopped && /Rename it back/.test(c0.threw || ""));
// Commands other than the Apps-list lookup (which only reads).
// What changed something (the Apps lookup, the running-process check and the links listing only read).
const changes = s => s.commands.filter(c => !/CurrentVersion\\Uninstall/.test(c) && !/Get-Process/.test(c) && !/dir \/al \/b/.test(c)).length;

// An install in a folder of its own, known from the Apps list.
const D = "D:/Börse & Co/finterm"; // non-ASCII and a space survive the console
let a0 = install({ installs: [D], registered: [D], answerYes: true });
check("GUI: an install in a folder of its own (Apps list): asked, removed, goes ahead",
      a0.asked === 1 && purged(a0, D) && a0.installed);
a0 = install({ cli: true, installs: [D], registered: [D] });
check("command line, no UpdateExisting: an install in a folder of its own stops the install",
      a0.stopped && !purged(a0, D) && (a0.threw || "").includes("D:\\Börse & Co\\finterm"));
a0 = install({ cli: true, installs: [], registered: ["D:/gone"] });
check("an Apps entry whose folder holds no install: ignored", a0.installed && !a0.refused);
a0 = install({ cli: true, installs: [PU], appsFails: true });
check("the Apps list unreadable: the usual folders still checked", a0.ifwRefused && !purged(a0, PU));
a0 = uninstall({ target: PU, installs: [PU], appsFails: true, answerYes: true });
check("uninstall, the Apps list unreadable: asked, warned; Yes removes the data",
      a0.asked === 1 && /can't be ruled out/.test(a0.questions[0] || "") && a0.commands.some(c => /rmdir/.test(c)));
a0 = uninstall({ target: PU, installs: [PU], appsFails: true, answerYes: false });
check("uninstall, the Apps list unreadable, No: the data stays", a0.asked === 1 && changes(a0) === 0);
a0 = uninstall({ target: PU, installs: [PU], registered: [PU], appsPartial: true, answerYes: false });
check("uninstall, some Apps entries unreadable: warned too", a0.asked === 1 && /can't be ruled out/.test(a0.questions[0] || ""));
a0 = install({ installs: [D], registered: [D], appsPartial: true, answerYes: true });
check("install, some Apps entries unreadable: the ones read still count", purged(a0, D) && a0.installed);
a0 = uninstall({ target: PU, installs: [PU], answerYes: true });
check("uninstall, the Apps list read: asked without the warning", a0.asked === 1 && !/ruled out/.test(a0.questions[0] || ""));
const lookup = a0.commands.find(c => /CurrentVersion\\Uninstall/.test(c)) || "";
check("the Apps lookup: not there is empty, can't open is unreadable, unreadable entries counted (none read: unreadable; some: partial)",
      /-not \(\$_\.FullyQualifiedErrorId -like 'PathNotFound\*'\) \} \| Measure-Object\)\.Count\) \{ 'UNREADABLE'; exit 1 \}; exit 0 \}/.test(lookup) &&
      // Restricted-safe, as an early warning (CI runs the lookup locked down
      // for real, the actual guard): no type literal but [uri]/[string] (any
      // case, with or without System.), no type by name, no method call on a
      // variable, no compiled or evaluated code.
      !/\[\s*(?!(?:system\.)?(?:uri|string)\s*\])[A-Za-z][\w.`+]*\s*[\]\[,`]/i.test(lookup) &&
      !/New-Object|Add-Type|Invoke-Expression|\biex\b|::new\(|-(as|is|isnot)\b|InvokeCommand|\.Invoke\(/i.test(lookup) &&
      !/\$[\w:]+(\.\w+)*\.\w+\(/.test(lookup) &&
      /-ErrorAction SilentlyContinue -ErrorVariable ev/.test(lookup) && /catch \{ \$bad\+\+ \}/.test(lookup) &&
      /if \(\$bad -gt 0 -and \$read -eq 0\) \{ 'UNREADABLE'; exit 1 \}; if \(\$bad -gt 0\) \{ 'PARTIAL' \}/.test(lookup) &&
      !/ErrorActionPreference|Test-Path/.test(lookup));
a0 = install({ installs: [PU], answerYes: true });
check("GUI update question: installed in its place (no folder page to choose on)",
      /installed in its place/.test(a0.questions[0] || "") && !/choose the folder/.test(a0.questions[0] || ""));
a0 = install({ cli: true, update: true, installs: [PU], answerYes: true });
check("command line update question: installed in its place", /installed in its place/.test(a0.questions[0] || ""));
a0 = uninstall({ target: PU, installs: [PU, D], registered: [D], answerYes: true });
check("uninstall beside an install in a folder of its own (Apps list): not asked, data stays",
      a0.asked === 0 && changes(a0) === 0);
for (const [own, entry] of [[PU, PU], [PU.replace(/\//g, "\\") + "\\", PU], [D, D], [D + "/", D.toUpperCase()]]) {
    a0 = uninstall({ target: own, installs: [norm(own)], registered: [entry], answerYes: true });
    check("uninstall alone, its own Apps entry (" + own + "): still asked, the data goes on Yes",
          a0.asked === 1 && a0.commands.some(c => /rmdir/.test(c)));
}

let s = install({ installs: [PU], answerYes: true, env: { ProgramFiles: "" } });
check("no ProgramFiles in the environment: a per-user install is not taken for one (no elevation)",
      purged(s, PU) && !s.commands.some(c => /runas/i.test(c)));
s = install({ kernel: "linux", target: "/home/u/finterm", installs: [PF] });
check("not a Windows rule elsewhere", s.installed && s.commands.length === 0 && s.asked === 0);

const removed = s => s.commands.some(c => /rmdir/.test(c) && /AppData.Local.finterm/.test(c));
s = uninstall({ target: PU, installs: [PU], answerYes: true });
check("uninstall, alone, Yes: the data goes", s.asked === 1 && removed(s));
check("uninstall's data removal: full paths", fullPaths(s));
s = uninstall({ target: PU, installs: [PU], answerYes: false });
check("uninstall, alone, No: the data stays", s.asked === 1 && changes(s) === 0);
s = uninstall({ target: PU, installs: [PU, PF], answerYes: true });
check("uninstall beside Program Files: not asked, data stays", s.asked === 0 && changes(s) === 0);
s = uninstall({ target: PF.replace(/\//g, "\\"), installs: [PU, PF], answerYes: true });
check("uninstall of Program Files beside per-user: not asked, data stays", s.asked === 0 && changes(s) === 0);

// The updater's copies beside the install go with the program, whatever the
// data answer — they are a whole finterm, not the user's data.
s = uninstall({ target: PU, installs: [PU], answerYes: false });
s.hooks.uninstalled();
const leftovers = s.commands.filter(c => /previous/.test(c));
check("uninstall removes the updater's copies (data kept)",
      leftovers.length === 1 && /AppData\\Local\\Programs'/.test(leftovers[0]) && fullPaths(s));
{
    const { ctx } = stubs({});
    vm.runInContext(controlSource, ctx);
    const re = new RegExp(vm.runInContext('updaterLeftoverPattern("finterm")', ctx));
    const yes = ["finterm.previous", "finterm.previous.old", "finterm.new", "finterm.ready-20261127120000",
                 "finterm.failed", "FINTERM.previous".toLowerCase()];
    const no = ["finterm", "finterm-backups", "finterm.previousX", "finterm.previous.bak", "otherfinterm.previous",
                "finterm.new-123"];
    check("leftover names matched", yes.every(n => re.test(n)));
    check("nothing else matched", no.every(n => !re.test(n)));
}

// The uninstall is the control script's alone. Hooked from the component
// script, it never ran: IFW's maintenance tool does not load that script, so
// a running finterm was not closed (its folder stayed, or its exe went to
// %TEMP%) and the data question was never asked (2026-11-29).
{
    const code = componentSource.replace(/\/\/.*$/gm, "");
    check("the component script hooks nothing to the uninstall (the maintenance tool never loads it)",
          !/uninstallation(Started|Finished)/.test(code) &&
          !/function (closeFinterm|cleanUserData|removeRuntime)\(/.test(code));
    const { ctx, seen } = stubs({ uninstall: true });
    vm.runInContext(controlSource, ctx);
    vm.runInContext("new Controller()", ctx);
    check("the maintenance tool's control script connects the uninstall",
          typeof seen.hooks.uninstall === "function" && typeof seen.hooks.uninstalled === "function");
}

// The wizard asks nothing: Welcome → Installing → Finished.
{
    const CUSTOM = "D:/Apps/finterm";
    let s = install({ installs: [] });
    check("GUI: the target, component, licence and start-menu pages are not shown; the ready page is",
          [1, 2, 3, 4].every(p => s.hiddenPages.includes(p)) && !s.hiddenPages.includes(5) && s.installed);
    {
        const st = stubs({});
        vm.runInContext(controlSource, st.ctx);
        vm.runInContext("new Controller()", st.ctx).ReadyForInstallationPageCallback();
        check("GUI: the ready page goes on by itself", st.seen.clicked.includes("next"));
    }
    s = install({ installs: [], targetHasFiles: true, answerYes: false });
    check("GUI: a folder holding other files: asked, No by default, nothing installed",
          s.questions.some(q => /already holds files/.test(q)) && s.stopped);
    s = install({ installs: [], targetHasFiles: true, answerYes: true });
    check("GUI: a folder holding other files, Yes: installs there", s.installed);
    s = install({ installs: [] });
    check("GUI: an empty or absent folder: nothing asked", s.asked === 0 && s.installed);
    s = install({ cli: true, installs: [] });
    check("command line: no page is touched", s.hiddenPages.length === 0 && s.installed);
    // The hidden start-menu page is what makes @StartMenuDir@ a full path: hidden,
    // the shortcut went to "finterm/finterm.lnk" — "Error during installation
    // process" in the wizard (2026-11-29). The controller makes it full itself.
    {
        const PROGRAMS = "C:/Users/u/AppData/Roaming/Microsoft/Windows/Start Menu/Programs";
        const gui = stubs({ installs: [] });
        Object.assign(gui.values, { StartMenuDir: "finterm", UserStartMenuProgramsPath: PROGRAMS });
        vm.runInContext(controlSource, gui.ctx);
        vm.runInContext("new Controller()", gui.ctx);
        check("GUI: the Start-menu folder is a full path in the user's Start menu",
              gui.values.StartMenuDir === PROGRAMS + "/finterm");
        const cli = stubs({ cli: true, installs: [] });
        Object.assign(cli.values, { StartMenuDir: "finterm", UserStartMenuProgramsPath: PROGRAMS });
        vm.runInContext(controlSource, cli.ctx);
        vm.runInContext("new Controller()", cli.ctx);
        check("command line: the Start-menu folder is left to IFW", cli.values.StartMenuDir === "finterm");
    }
    // An update installs where the installed copy was.
    let st = stubs({ installs: [CUSTOM], registered: [CUSTOM], answerYes: true });
    vm.runInContext(controlSource, st.ctx);
    vm.runInContext("new Controller()", st.ctx).IntroductionPageCallback();
    check("GUI update of a copy in a folder of its own: installs into that folder", norm(st.values.TargetDir) === CUSTOM);
    st = stubs({ installs: [PF], answerYes: true });
    vm.runInContext(controlSource, st.ctx);
    vm.runInContext("new Controller()", st.ctx).IntroductionPageCallback();
    check("GUI update of a Program Files copy: installs per user", norm(st.values.TargetDir) === PU);
    st = stubs({ cli: true, update: true, installs: [CUSTOM], registered: [CUSTOM], target: "E:/Other", answerYes: true });
    vm.runInContext(controlSource, st.ctx);
    vm.runInContext("new Controller()", st.ctx);
    check("command line with TargetDir=: the copy is removed, and the asked-for folder stays",
          purged(st.seen, CUSTOM) && !st.values.FintermInstallRefused && norm(st.values.TargetDir) === "E:/Other");
    st = stubs({ installs: [PU], answerYes: true });
    vm.runInContext(controlSource, st.ctx);
    vm.runInContext("new Controller()", st.ctx).IntroductionPageCallback();
    check("GUI: the removal shows a window of its own (the wizard can't repaint meanwhile)",
          st.seen.commands.some(c => /purge/.test(c) && /Windows\.Forms/.test(c) && /Get-Process -Id FINTERMPID/.test(c) &&
                                     /\$w\.HasExited/.test(c)));
    st = stubs({ cli: true, update: true, installs: [PU] });
    vm.runInContext(controlSource, st.ctx);
    vm.runInContext("new Controller()", st.ctx);
    check("command line: no window", st.seen.commands.length > 0 && !st.seen.commands.some(c => /Windows\.Forms/.test(c)));
}

// Uninstalling: the Python tools go with the program; the data only when asked.
{
    const rmdir = (st, name) => st.commands.some(c => /rmdir \/s \/q/.test(c) && c.replace(/\\/g, "/").includes(name));
    let st = uninstall({ target: PU, installs: [PU], runtimeThere: true, answerYes: false });
    check("uninstall, data kept: the Python tools (venvs, python, uv-cache) are removed, the data folder is not",
          rmdir(st, "finterm/venv-numpy1") && rmdir(st, "finterm/uv-cache") && rmdir(st, "finterm/python") &&
          !st.commands.some(c => /rmdir/.test(c) && /AppData.Local.finterm"/.test(c)));
    st = uninstall({ target: PU, installs: [PU], runtimeThere: true, answerYes: false, fintermUpdate: true });
    check("an update's removal of the copy it replaces (FintermUpdate=true): the Python tools stay",
          !rmdir(st, "finterm/venv-numpy1"));
    st = uninstall({ target: PU, installs: [PU, D], registered: [D], runtimeThere: true, answerYes: false });
    check("another install uses the data: the Python tools stay", !rmdir(st, "finterm/venv-numpy1"));
    for (const user of ["a@b@c", "a@b,c&d"]) {
        const home = "C:\\Users\\" + user;
        st = uninstall({ target: PU, installs: [PU], runtimeThere: true, answerYes: true,
                         env: { LOCALAPPDATA: home + "\\AppData\\Local", APPDATA: home + "\\AppData\\Roaming",
                                TEMP: home + "\\AppData\\Local\\Temp", USERPROFILE: home } });
        // Every command naming the user's folders (none may carry the @ itself).
        const onRoot = st.commands.filter(c => /Users.a(\[char\]|\b)|\[char\]64/.test(c) && !/CurrentVersion/.test(c));
        check("a data folder with @ in its path (" + user + "): every command on it spells it [char]64, and cmd " +
              "gets it quoted from %FINTERM_P%",
              onRoot.length > 3 && onRoot.every(c => /\[char\]64/.test(c)) &&
              st.commands.some(c => /rmdir \/s \/q '"%FINTERM_P%"'/.test(c)));
    }
    st = uninstall({ target: PU, installs: [PU], runtimeThere: true, answerYes: false, held: ["uv-cache"] });
    check("a held file keeps one folder: the question says most went and which stays",
          /with most of the Python tools/.test(st.questions[0] || "") && /uv-cache could not be removed/.test(st.questions[0] || ""));
    const all = ["venv-numpy1", "venv-numpy2", "python", "uv", "uv-cache", "models", "runtime", "updates"];
    st = uninstall({ target: PU, installs: [PU], runtimeThere: true, answerYes: false, held: all.slice(0, 6) });
    check("most folders held: the question says some went", /with some of the Python tools/.test(st.questions[0] || ""));
    st = uninstall({ target: PU, installs: [PU], runtimeThere: true, answerYes: false, held: all });
    check("every folder held: the question says none was removed in full, and that finterm sets them up again",
          /none could be removed in full/.test(st.questions[0] || "") && !/most of/.test(st.questions[0] || ""));
    st = uninstall({ target: PU, installs: [PU], runtimeThere: true, answerYes: false, linkedVenvs: ["venv-numpy2"] });
    const delOf = name => st.commands.some(c => /del \/f \/q/.test(c) && c.replace(/\\/g, "/").includes(name));
    check("a venv that is a link keeps its marker; the other venv's and the sentinel go",
          !delOf("venv-numpy2/.packages_installed") && delOf("venv-numpy1/.packages_installed") &&
          delOf("finterm/.setup_complete"));
    st = uninstall({ target: PU, installs: [PU], runtimeThere: true, answerYes: false, runtimeInUse: true });
    check("something runs from the data folder (the Python daemon): the Python tools stay, and the question says so",
          !rmdir(st, "finterm/venv-numpy1") && /Python tools it downloaded stay/.test(st.questions[0] || ""));
    st = uninstall({ target: PU, installs: [PU], runtimeThere: true, answerYes: false });
    const del = st.commands.findIndex(c => /del \/f \/q/.test(c) && /packages_installed/.test(c));
    const rm = st.commands.findIndex(c => /rmdir \/s \/q/.test(c) && /venv-numpy1/.test(c));
    check("the venvs' ready markers go before the venvs (a removal stopped part-way reads as not set up)",
          del >= 0 && rm > del && /with the Python tools it downloaded\./.test(st.questions[0] || ""));
}

// IFW replaces "@<text>@" in installer.execute's arguments with that installer
// value (empty for none): no command may carry an "@" (PowerShell's @(...)
// arrays were cut out of the Apps-list lookup that way).
check("no command given to installer.execute holds an @", withAt.length === 0);
if (withAt.length) console.log("  " + withAt.slice(0, 3).join("\n  "));

// Every PowerShell script the installer runs parses in Windows PowerShell 5.1
// — the powershell.exe it starts. A parse error fails the whole script, and the
// stub above never runs them: a helper named From (a reserved word there)
// stopped "close finterm before removing it" from ever running, so an uninstall
// with finterm open left its folder (2026-11-29). Windows only: that parser.
if (process.platform === "win32") {
    const os = require("os"), path = require("path"), { spawnSync } = require("child_process");
    const list = path.join(os.tmpdir(), "finterm-installer-ps-" + process.pid + ".json");
    fs.writeFileSync(list, JSON.stringify([...psScripts]), "utf8");
    const parse =
        "$e = 0; foreach ($s in (Get-Content -Raw -Encoding UTF8 $env:FINTERM_PS_LIST | ConvertFrom-Json)) { " +
        "$t = $null; $errs = $null; " +
        "[void][System.Management.Automation.Language.Parser]::ParseInput($s, [ref]$t, [ref]$errs); " +
        "foreach ($x in $errs) { $e++; Write-Output ('  ' + $x.Message + ' | ' + $x.Extent.Text + ' | in: ' + " +
        "$s.Substring(0, [Math]::Min(100, $s.Length))) } }; exit $e";
    const sys = path.join(process.env.SystemRoot || "C:\\Windows", "System32", "WindowsPowerShell", "v1.0", "powershell.exe");
    const r = spawnSync(sys, ["-NoProfile", "-ExecutionPolicy", "Bypass", "-Command", parse],
                        { env: { ...process.env, FINTERM_PS_LIST: list }, encoding: "utf8" });
    fs.unlinkSync(list);
    check("every PowerShell script the installer runs (" + psScripts.size + ") parses in Windows PowerShell 5.1",
          psScripts.size > 0 && r.status === 0);
    if (r.status !== 0) console.log((r.stdout || "") + (r.stderr || "") + (r.error ? String(r.error) : ""));

    // The removals, really run: cmdOn's commands started as IFW starts them.
    // installer.execute is QProcess, which quotes an argument holding a space
    // or a quote and escapes inner quotes as \" — node's spawnSync quotes by
    // the same rule. A `rmdir "path"` handed to cmd that way never removed
    // anything ("The filename, directory name, or volume label syntax is
    // incorrect", hidden), so no uninstall removed the Python tools, nor the
    // data on Yes (2026-11-29).
    const live = stubs({});
    vm.runInContext(controlSource, live.ctx);
    live.ctx.installer.execute = (p, a) => {
        const x = spawnSync(p, a || [], { encoding: "utf8" });
        return [x.stdout || "", String(x.status)];
    };
    const base = fs.mkdtempSync(path.join(os.tmpdir(), "finterm-rm-"));
    const gone = [];
    for (const name of ["plain", "with space", "a&b (1);x,y", "it's"]) {
        const dir = path.join(base, name);
        fs.mkdirSync(path.join(dir, "sub"), { recursive: true });
        fs.writeFileSync(path.join(dir, "sub", "f.txt"), "x");
        vm.runInContext("cmdOn('rmdir /s /q', " + JSON.stringify(dir) + ")", live.ctx);
        if (!fs.existsSync(dir)) gone.push(name);
    }
    fs.rmSync(base, { recursive: true, force: true });
    check("cmdOn really removes a folder, started as IFW starts it (plain, a space, & ( ) ; ,, an apostrophe): " +
          gone.length + "/4", gone.length === 4);
}

console.log(failures + " failure(s)");
process.exit(failures ? 1 : 0);

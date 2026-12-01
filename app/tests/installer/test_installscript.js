// tests/installer/test_installscript.js — the rules of finterm's QtIFW scripts
// (Windows), run with IFW's objects stubbed:
//   - controlscript.qs, the wizard: nothing is run or asked before the
//     wizard is on screen (IFW calls the introduction page's callback before
//     it shows it); the installed copy is updated when the install begins, by
//     programs run on IFW's thread (performOperation — never the blocking
//     installer.execute), and never from a newer version down.
//   - the command line: only with UpdateExisting=true — without it, nothing is
//     removed and an installed finterm stops the install.
//   - a refusal is recorded, and createOperations throws on it: the one stop.
//     The script never closes the wizard itself.
//   - the maintenance tool: the data question comes first, then finterm does
//     its own clean-up (finterm.exe --uninstall-support), and what stayed is
//     said. Data and Python tools are kept when another install shares them,
//     or that can't be ruled out.
//   - installscript.qs: the install's shortcuts, and no uninstall hooks.
//   - both: Windows' tools only by full path; no "@" in an argument (IFW cuts
//     "@...@"); every PowerShell script parses in Windows PowerShell 5.1
//     (Windows only), and the Apps lookup is run for real by the Windows
//     release job.
// Usage: node test_installscript.js <installscript.qs> <controlscript.qs>

const fs = require("fs"), vm = require("vm");
const componentSource = fs.readFileSync(process.argv[2], "utf8");
const controlSource = fs.readFileSync(process.argv[3], "utf8");
let failures = 0;
const withAt = []; // arguments given to IFW holding "@"
const psScripts = new Set(); // every PowerShell -Command script the scripts run
function check(name, ok) { console.log((ok ? "ok   - " : "FAIL - ") + name); if (!ok) ++failures; }

const PF = "C:/Program Files/finterm", PU = "C:/Users/u/AppData/Local/Programs/finterm";
const norm = p => String(p).replace(/\\/g, "/").replace(/\/+$/, "");

// o: installs (folders with a maintenance tool), cli, update
// (UpdateExisting=true), inUse (folders something runs from: the rename test
// fails), retry (the in-use question's answer: closes what was open),
// purgeFails, removeCode (what the removal script ends with instead),
// stranded (folders whose copy an interrupted update left at
// <folder>.finterm-check), folderStays, registered ([{dir, version}] in the
// Apps list), appsFails, appsPartial, toolsBroken (PowerShell does not
// start), targetHasFiles, answerYes, uninstall, fintermUpdate, support (what
// finterm.exe --uninstall-support reports; null: it did not run), stillOpen
// (a finterm that does not close: until Retry, with retry).
function stubs(o) {
    const seen = { hiddenPages: [], clicked: [], questions: [], informed: [], said: [], purgedDirs: [], operations: 0,
                   asked: 0, warned: 0, rejected: 0, executed: 0, threaded: 0, commands: [], unstarted: 0, hooks: {},
                   support: [] };
    const hook = n => ({ connect: f => { seen.hooks[n] = f; } });
    const env = Object.assign({ SystemRoot: "C:\\Windows", ProgramFiles: "C:\\Program Files",
                                LOCALAPPDATA: "C:\\Users\\u\\AppData\\Local", APPDATA: "C:\\Users\\u\\AppData\\Roaming",
                                TEMP: "C:\\t", USERPROFILE: "C:\\Users\\u" }, o.env || {});
    let installs = (o.installs || []).slice(), folders = installs.concat(o.targetHasFiles ? [norm(o.target || PU)] : []);
    const values = Object.assign({ TargetDir: o.target || PU, ProductVersion: "4.2.6", HomeDir: "C:\\Users\\u",
                                   StartMenuDir: "finterm" }, o.values || {});
    if (o.update) values.UpdateExisting = "true";
    if (o.fintermUpdate) values.FintermUpdate = "true";
    let inUse = (o.inUse || []).slice(), stranded = (o.stranded || []).slice(), closed = false;
    const files = {}; // what the programs wrote, by path
    const inLine = (line, d) => norm(line).toLowerCase().includes(d.toLowerCase());
    const ci = (a, b) => a.toLowerCase() === b.toLowerCase(); // Windows: case-insensitive

    // A PowerShell script, as the control script hands it over: what it would
    // Say and the code it would be Done with.
    function powershell(script) {
        script = script.replace(/' \+ \[char\]64 \+ '/g, "@"); // (as PowerShell reads a path with an @)
        if (/CurrentVersion\\Uninstall'/.test(script)) {
            if (o.appsFails) return ["", 1];
            const lines = (o.registered || []).map(e => "L " + encodeURIComponent(e.dir.replace(/\//g, "\\")) + " " +
                                                        encodeURIComponent(e.version || ""));
            return [lines.join("\r\n"), o.appsPartial ? 2 : 0];
        }
        if (/IO\.Directory\]::Move/.test(script)) { // the rename test, then the uninstaller
            if (inUse.some(d => inLine(script, d))) return ["", 103];
            if (o.removeCode) {
                if (o.removeCode === 104) { // moved aside, not back
                    const aside = installs.filter(d => inLine(script, d));
                    installs = installs.filter(d => !aside.includes(d));
                    stranded.push(...aside);
                }
                return ["", o.removeCode];
            }
            if (o.purgeFails) return ["", 101];
            const gone = installs.filter(d => inLine(script, d));
            seen.purgedDirs.push(...gone);
            installs = installs.filter(d => !gone.includes(d));
            if (!o.folderStays) folders = folders.filter(d => !gone.includes(d));
            return ["", 0];
        }
        if (/Get-ChildItem -LiteralPath .* -Force/.test(script)) return ["", o.targetHasFiles ? 1 : 0];
        if (/--uninstall-support/.test(script)) { // finterm's own clean-up
            seen.support.push(script);
            if (o.support === null) return ["", 1];
            const open = o.stillOpen && !closed;
            return [(open ? ["in-use"] : o.support || []).join("\r\n"), 0];
        }
        if (/CloseMainWindow/.test(script)) return ["", o.stillOpen && !closed ? 1 : 0]; // closing finterm
        return ["", 0];
    }
    // A program started, however: by installer.execute or the Execute operation.
    function started(program, args) {
        const line = program + " " + args.join(" ");
        seen.commands.push(line);
        [program].concat(args).forEach(a => { if (String(a).includes("@")) withAt.push(line.slice(0, 120)); });
        // Only what a broken PATH can't touch starts: Windows' tools by full path.
        if (!/^C:\\Windows\\System32\\/i.test(program) || o.toolsBroken) { ++seen.unstarted; return; }
        const at = args.findIndex(x => /^-Command$/i.test(String(x)));
        const script = String(args[at + 1]);
        psScripts.add(script);
        const fo = /\$fo = '([^']+)'/.exec(script), fc = /\$fc = '([^']+)'/.exec(script);
        const [said, code] = powershell(script);
        if (said) files[fo[1]] = said;
        files[fc[1]] = String(code);
    }
    const objects = {
        console: { log() {} },
        systemInfo: { kernelType: o.kernel || "winnt" },
        installer: {
            isInstaller: () => !o.uninstall, isCommandLineInstance: () => !!o.cli,
            setDefaultPageVisible: (page, visible) => { if (!visible) seen.hiddenPages.push(page); },
            value: k => values[k] || "", setValue: (k, v) => { values[k] = v; },
            environmentVariable: n => env[n] || "",
            fileExists: p => {
                const q = norm(p);
                return Object.keys(files).some(f => ci(norm(f), q)) ||
                       installs.some(d => ci(q, d + "/FintermMaintenanceTool.exe")) || folders.some(d => ci(q, d)) ||
                       (!!o.targetHasExe && ci(q, norm(values.TargetDir) + "/finterm.exe")) ||
                       stranded.some(d => ci(q, d + ".finterm-check/FintermMaintenanceTool.exe"));
            },
            readFile: p => { const k = Object.keys(files).find(f => ci(norm(f), norm(p))); return k ? files[k] : ""; },
            versionMatches: (version, requirement) => { // ">x": newer than x; ">=x": x or newer
                const n = v => v.split(".").map(Number), a = n(version), b = n(requirement.replace(/^[<=>]+/, ""));
                for (let i = 0; i < 3; ++i) if ((a[i] || 0) !== (b[i] || 0)) return (a[i] || 0) > (b[i] || 0);
                return /=/.test(requirement);
            },
            execute: (p, a) => { ++seen.executed; started(p, a || []); return ["", 0]; },
            performOperation: (name, a) => { ++seen.threaded; if (name === "Execute") started(a[0], a.slice(1)); return true; },
            installationStarted: hook("install"),
            uninstallationStarted: hook("uninstall"), uninstallationFinished: hook("uninstalled"),
        },
        gui: { rejectWithoutPrompt: () => { ++seen.rejected; }, clickButton: b => { seen.clicked.push(b); },
               currentPageWidget: () => ({}),
               findChild: () => ({ set text(t) { seen.said.push(t); } }) },
        buttons: { NextButton: "next", CommitButton: "commit", FinishButton: "finish" },
        QInstaller: { Introduction: 0, TargetDirectory: 1, ComponentSelection: 2, LicenseCheck: 3, StartMenuSelection: 4,
                      ReadyForInstallation: 5, PerformInstallation: 6, InstallationFinished: 7 },
        component: { createOperations: () => { ++seen.operations; }, addOperation() {} },
        QMessageBox: { Yes: 1, No: 2, Ok: 4, Retry: 8, Cancel: 16,
                       warning: () => {
                           ++seen.warned;
                           if (o.retry) { inUse = []; closed = true; }
                           return o.retry ? 8 : 16;
                       },
                       information: (id, title, text) => { seen.informed.push(String(text)); },
                       question: (id, title, text) => { ++seen.asked; seen.questions.push(String(text)); return o.answerYes ? 1 : 2; } },
    };
    // IFW gives each script its own engine; they share the installer (and
    // its values).
    const engine = () => vm.createContext(Object.assign({}, objects));
    return { ctx: engine(), engine, seen, left: () => installs, values };
}

// The installer, as IFW runs it: the control script loads; the wizard shows
// its first page (whose callback, if any, IFW calls BEFORE the wizard is
// visible); the install begins (installationStarted), then the component's
// operations are created.
function install(o) {
    const { ctx, engine, seen, left, values } = stubs(o);
    vm.runInContext(controlSource, ctx);
    const c = vm.runInContext("new Controller()", ctx);
    if (!o.cli && typeof c.IntroductionPageCallback === "function")
        c.IntroductionPageCallback();
    seen.beforeShown = { commands: seen.commands.length, asked: seen.asked + seen.warned };
    if (!o.cli && seen.hooks.install)
        seen.hooks.install();
    seen.left = left();
    // On the command line IFW's own check comes next (installationAllowedToDirectory):
    // a target folder holding a maintenance tool is refused before any component script.
    seen.ifwRefused = !!o.cli && seen.left.includes(norm(values.TargetDir));
    if (!seen.ifwRefused) {
        const comp = engine();
        vm.runInContext(componentSource, comp);
        try { vm.runInContext("new Component()", comp).createOperations(); } catch (e) { seen.threw = String(e); }
    }
    seen.installed = seen.operations === 1;
    seen.refused = String(values.FintermInstallRefused || "");
    seen.target = norm(values.TargetDir);
    seen.values = values;
    return seen;
}

// The maintenance tool uninstalling: it loads the control script, never the
// component script.
function uninstall(o) {
    const { ctx, seen } = stubs(Object.assign({ uninstall: true }, o));
    vm.runInContext(controlSource, ctx);
    vm.runInContext("new Controller()", ctx);
    seen.hooks.uninstall();
    seen.hooks.uninstalled();
    return seen;
}

const purged = (s, dir) => s.purgedDirs.includes(dir);
const ranAs = (s, re) => s.commands.some(c => re.test(c));

// ── The wizard ──────────────────────────────────────────────────────────────
let s = install({});
check("a first install: nothing in the way, installed", s.installed && !s.refused && s.purgedDirs.length === 0);
check("the wizard hides the pages that ask nothing (folder, components, licence, start menu)",
      [1, 2, 3, 4].every(p => s.hiddenPages.includes(p)) && !s.hiddenPages.includes(5));
check("the Start-menu folder is a full path", /Start Menu\/Programs\/finterm$/.test(norm(s.values.StartMenuDir)));
s = install({ values: { UserStartMenuProgramsPath: "C:\\Users\\u\\SM\\Programs" } });
check("… IFW's own when it has one", norm(s.values.StartMenuDir) === "C:/Users/u/SM/Programs/finterm");

s = install({ installs: [PU], registered: [{ dir: PU, version: "4.2.5" }] });
check("nothing runs and nothing is asked before the wizard is on screen",
      s.beforeShown.commands === 0 && s.beforeShown.asked === 0);
check("an installed copy is updated when the install begins: removed by its own uninstaller, then installed",
      purged(s, PU) && s.installed && !s.refused);
check("… without a question (the installer was started to install; the data is kept)", s.asked === 0);
check("… finterm is asked to quit first, in every profile",
      s.commands.findIndex(c => /--quit/.test(c) && /profiles\.json/.test(c)) >= 0 &&
      s.commands.findIndex(c => /--quit/.test(c)) < s.commands.findIndex(c => /purge FintermUpdate=true/.test(c)));
{
    // 4.2.4 and before take any argument as "open a window" (and start a
    // whole finterm for a profile that isn't running): never sent --quit.
    const old = install({ installs: [PU], registered: [{ dir: PU, version: "4.2.4" }] });
    const unknown = install({ installs: [PU] });
    check("a finterm older than --quit (or of unknown version) is asked by its windows only, never sent --quit",
          purged(old, PU) && !ranAs(old, /--quit/) && ranAs(old, /CloseMainWindow/) && !ranAs(unknown, /--quit/));
}
check("… the uninstaller keeps the data and asks nothing (FintermUpdate=true --default-answer)",
      ranAs(s, /purge FintermUpdate=true --default-answer --confirm-command/));
check("… and opens no window of its own", ranAs(s, /\$si\.WindowStyle = 'Hidden'/));
check("the wizard's programs run on IFW's thread (the window stays live), never by installer.execute",
      s.threaded > 0 && s.executed === 0);
check("what is going on is said on the page", s.said.some(t => /Removing the installed finterm/.test(t)));
check("the script never closes the wizard itself", s.rejected === 0);
check("no hidden helper window, no encoded command",
      !ranAs(s, /EncodedCommand/) && !ranAs(s, /Windows\.Forms/) && !/busyWindow/.test(controlSource));

// A Program Files copy (4.0.10 and before): removed elevated, installed per user.
s = install({ installs: [PF] });
check("a Program Files copy is removed with Windows' permission, and finterm installs per user",
      purged(s, PF) && s.installed && s.target === PU && ranAs(s, /\$si\.Verb = 'runas'/));
s = install({ installs: [PF], removeCode: 107 });
check("permission declined: nothing installs, and it is said", !s.installed && /permission was not given/.test(s.threw || ""));

// A copy in a folder of its own, known from the Apps list.
const D = "D:/Börse & Co/finterm"; // non-ASCII and a space survive
s = install({ installs: [D], registered: [{ dir: D, version: "4.2.5" }] });
check("a copy in a folder of its own is found by the Apps list and updated in place",
      purged(s, D) && s.installed && s.target === D);
s = install({ installs: [PU], appsFails: true });
check("the Apps list unreadable: the usual folders are still checked", purged(s, PU) && s.installed);
s = install({ installs: [PU], toolsBroken: true });
check("PowerShell does not start: nothing installs, and it is said (never read as an answer)",
      !s.installed && s.purgedDirs.length === 0 && /could not/.test(s.threw || ""));

// Never down.
s = install({ installs: [PU], registered: [{ dir: PU, version: "4.3.0" }] });
check("a newer finterm is not replaced by an older installer: nothing changed, and it is said",
      !purged(s, PU) && !s.installed && /4\.3\.0, newer than this installer's 4\.2\.6/.test(s.threw || ""));
s = install({ installs: [PU], registered: [{ dir: PU, version: "4.2.6" }] });
check("the same version is installed again (a repair)", purged(s, PU) && s.installed);

// In use.
s = install({ installs: [PU], inUse: [PU], retry: true });
check("in use: the user is asked, and Retry goes on once it is closed", s.warned === 1 && purged(s, PU) && s.installed);
s = install({ installs: [PU], inUse: [PU] });
check("in use, Cancel: nothing changed, and it is said",
      s.warned === 1 && !purged(s, PU) && !s.installed && /is in use/.test(s.threw || "") && /Nothing was changed/.test(s.threw || ""));

// What can go wrong removing it.
for (const [code, text] of [[101, /uninstaller failed/], [105, /did not start/], [106, /finterm-check/], [110, /restricted/],
                            [109, /could not be run with Windows' permission/], [42, /error 42/]]) {
    s = install({ installs: [PU], removeCode: code });
    check("removal ends with " + code + ": nothing installs, the reason said", !s.installed && text.test(s.threw || ""));
}
s = install({ installs: [PU], removeCode: 104 });
check("the copy could not be moved back: said where it is", !s.installed && /Rename it back/.test(s.threw || ""));
s = install({ stranded: [PU] });
check("a copy an interrupted update left aside stops the install before anything", !s.installed && /interrupted update/.test(s.threw || ""));
s = install({ installs: [PU], folderStays: true });
check("uninstalled but its folder stays: nothing installs into it", !s.installed && /is still there/.test(s.threw || ""));
check("a refusal names the log", /finterm-setup\.log/.test(s.threw || ""));

// A folder that is not finterm's.
s = install({ targetHasFiles: true });
check("a folder with other files: asked, No by default — nothing installs", s.asked === 1 && !s.installed && /holds other files/.test(s.threw || ""));
s = install({ targetHasFiles: true, answerYes: true });
check("… Yes installs", s.asked === 1 && s.installed);
s = install({ targetHasFiles: true, targetHasExe: true });
check("… what is left of an earlier finterm is named as such", /earlier finterm/.test(s.questions[0] || ""));

// ── The command line ────────────────────────────────────────────────────────
s = install({ cli: true, installs: [PU] });
check("the command line without UpdateExisting: nothing removed, the install stopped by IFW's folder check",
      !purged(s, PU) && s.ifwRefused && !s.installed);
s = install({ cli: true, installs: [PF] });
check("… a copy elsewhere: refused by finterm, said how to update",
      !purged(s, PF) && !s.installed && /UpdateExisting=true/.test(s.threw || ""));
s = install({ cli: true, update: true, installs: [PU], registered: [{ dir: PU, version: "4.2.5" }] });
check("UpdateExisting=true updates", purged(s, PU) && s.installed && s.asked === 0);
check("the command line runs its programs directly", s.executed > 0 && s.threaded === 0);
s = install({ cli: true, update: true, installs: [PU], inUse: [PU] });
check("… in use: refused without asking (nobody to ask)", s.warned === 0 && !s.installed && /is in use/.test(s.refused));
s = install({ cli: true, update: true, installs: [PU], registered: [{ dir: PU, version: "9.0.0" }] });
check("… never down, there either", !purged(s, PU) && !s.installed);
s = install({ kernel: "linux", installs: [PU] });
check("not Windows: the script does nothing", s.commands.length === 0 && s.hiddenPages.length === 0);

// ── The uninstall ───────────────────────────────────────────────────────────
const support = st => st.support[0] || "";
let st = uninstall({ installs: [PU] });
check("uninstall: the data question comes first, No by default",
      st.asked === 1 && st.support.length === 1 && /Also remove your data/.test(st.questions[0]) &&
      /can't be undone/.test(st.questions[0]));
check("… then finterm does its own clean-up, keeping the data, and is waited for",
      /Start-Process -FilePath \$exe -Wait/.test(support(st)) && /'--uninstall-support'/.test(support(st)) &&
      !/--remove-data/.test(support(st)) && /Programs\\finterm\\finterm\.exe'/.test(support(st)));
check("… all done: nothing more is said", st.informed.length === 0);
st = uninstall({ installs: [PU], answerYes: true });
check("uninstall, Yes: the data goes too", /'--remove-data'/.test(support(st)));
st = uninstall({ installs: [PU], fintermUpdate: true });
check("an update's uninstall asks nothing, keeps everything and only closes its own finterm",
      st.asked === 0 && st.support.length === 0 && ranAs(st, /--quit/) && st.informed.length === 0);
st = uninstall({ installs: [PU, PF], target: PU, answerYes: true });
check("another install shares the data: not asked, all kept, the other install's finterm left running",
      st.asked === 0 && st.support.length === 0 && ranAs(st, /RunningFrom \$dir/) && st.informed.length === 0);
st = uninstall({ installs: [PU], appsFails: true, answerYes: true });
check("another install can't be ruled out (the Apps list unreadable): kept as well — and said, with where",
      st.asked === 0 && st.support.length === 0 && st.informed.length === 1 &&
      /can't be ruled out/.test(st.informed[0]) && /AppData\\Local\\finterm/.test(st.informed[0]));
st = uninstall({ installs: [PU], support: ["runtime-stayed"] });
check("Python tools that could not be removed: said, with where they are",
      st.informed.length === 1 && /could not be removed/.test(st.informed[0]) && /AppData\\Local\\finterm/.test(st.informed[0]));
st = uninstall({ installs: [PU], answerYes: true, support: ["data-stayed"] });
check("data that could not be removed: said", st.informed.length === 1 && /your data could not be removed/.test(st.informed[0]));
st = uninstall({ installs: [PU], stillOpen: true, retry: true });
check("a finterm still open: the user is asked to close it, and Retry does the clean-up",
      st.warned === 1 && st.support.length === 2 && st.informed.length === 0);
st = uninstall({ installs: [PU], stillOpen: true });
check("… Ignore goes on, and what stays is said", st.warned === 1 && st.informed.length === 1 && /still open/.test(st.informed[0]));
st = uninstall({ installs: [PU], cli: true, stillOpen: true });
check("… the command line asks nobody", st.warned === 0 && st.support.length === 1);
st = uninstall({ installs: [PU], support: null });
check("finterm.exe did not run: said — never read as done", st.informed.length === 1 && /did not run/.test(st.informed[0]));
check("what the in-app updater kept beside the install, and its sign-in recovery, go with the program",
      ranAs(st, /RunOnce/) && ranAs(st, /previous/));
{
    const { ctx } = stubs({ uninstall: true });
    vm.runInContext(controlSource, ctx);
    const re = new RegExp(vm.runInContext('updaterLeftoverPattern("finterm")', ctx));
    const yes = ["finterm.previous", "finterm.previous.old", "finterm.new", "finterm.ready-20261127120000", "finterm.failed",
                 "finterm.removing", "finterm.removing-20261201120000"];
    const no = ["finterm", "finterm-backups", "finterm.previousX", "finterm.previous.bak", "otherfinterm.previous",
                "finterm.new-123"];
    check("the updater's leftover names are matched, nothing else", yes.every(n => re.test(n)) && no.every(n => !re.test(n)));
}

// ── The scripts themselves ──────────────────────────────────────────────────
{
    const code = componentSource.replace(/\/\/.*$/gm, "");
    check("the component script hooks nothing to the uninstall (the maintenance tool never loads it)",
          !/uninstallation(Started|Finished)/.test(code));
    const control = controlSource.replace(/\/\/.*$/gm, "");
    check("the control script does its work when the install begins, not on the introduction page",
          !/IntroductionPageCallback/.test(control) && /installationStarted\.connect/.test(control));
    check("the uninstall's work is finterm's own: none of it is written into the maintenance tool",
          !/rmdir|cmdkey|reg\.exe|venv-numpy/.test(control));
    check("finterm.exe is started through PowerShell, which spells its path (IFW would cut an @...@ out of it)",
          !/start\(toWin\(dir/.test(control));
    check("Windows only: no macOS or Linux branches", !/darwin|\/bin\/|Library\/Application Support/.test(control));
}
// The Apps lookup, by its structure (its branches need a registry: the
// Windows release job runs it for real, restricted too).
{
    const all = install({ installs: [PU], registered: [{ dir: PU, version: "4.2.5" }] });
    const lookup = all.commands.find(c => /CurrentVersion\\Uninstall'/.test(c)) || "";
    check("the Apps lookup: this user's entries, both names finterm has had, folder and version escaped",
          /HKCU:\\Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall'/.test(lookup) &&
          /'finterm', 'io\.github\.yumima\.finterm'/.test(lookup) &&
          (lookup.match(/\[uri\]::EscapeDataString/g) || []).length === 2);
    check("… asked once", all.commands.filter(c => /CurrentVersion\\Uninstall'/.test(c)).length === 1);
    check("every script ends by saying how (Done), and logs it",
          all.commands.filter(c => /powershell\.exe/.test(c)).every(c => /; Done 0$/.test(c) && /finterm-setup\.log/.test(c)));
    check("Windows' tools only by full path", all.unstarted === 0);
}

// IFW replaces "@<text>@" in the arguments it is given with that installer
// value (empty for none): none may carry an "@" (PowerShell's @(...) arrays
// were cut out of the Apps-list lookup that way). A path with one is spelled
// [char]64.
{
    const at = install({ installs: ["C:/Users/a@b/finterm@home"], registered: [{ dir: "C:/Users/a@b/finterm@home", version: "4.2.5" }],
                         target: "C:/Users/a@b/finterm@home" });
    check("a folder with @ in its name is updated", purged(at, "C:/Users/a@b/finterm@home") && at.installed);
}
check("no argument given to IFW holds an @", withAt.length === 0);
if (withAt.length) console.log("  " + withAt.slice(0, 3).join("\n  "));

// Every PowerShell script the installer runs parses in Windows PowerShell 5.1
// — the powershell.exe it starts. A parse error fails the whole script, and
// the stub above never runs them: a helper named From (a reserved word there)
// stopped "close finterm before removing it" from ever running (2026-11-29).
// Windows only: that parser.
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

    // One script really run, as IFW starts it (QProcess quotes an argument as
    // node's spawnSync does): what it says and how it ends come back through
    // its two files, where the control script reads them.
    const live = stubs({});
    vm.runInContext(controlSource, live.ctx);
    const tmp = fs.mkdtempSync(path.join(os.tmpdir(), "finterm installer test "));
    const real = { read: p => { try { return fs.readFileSync(p, "utf8"); } catch (e) { return ""; } } };
    Object.assign(live.ctx.installer, {
        environmentVariable: n => (n === "TEMP" ? tmp : process.env[n] || ""),
        isCommandLineInstance: () => true,
        execute: (p, a) => { spawnSync(p, a, { encoding: "utf8" }); return ["", 0]; },
        readFile: p => real.read(p), fileExists: p => fs.existsSync(p),
    });
    const got = vm.runInContext("ps('a test', \"Say 'one'; Say 'two'; Done 7\")", live.ctx);
    check("a script's lines and code come back through its files", !!got && got[1] === 7 && /one\r?\ntwo/.test(got[0]));
    check("… and the run is in the log", /a test: 7/.test(real.read(path.join(tmp, "finterm-setup.log"))));
    const none = vm.runInContext("ps('ends without Done', \"$x = 1\")", live.ctx);
    check("a script that runs to its end is Done 0", !!none && none[1] === 0);
    fs.rmSync(tmp, { recursive: true, force: true });
}

console.log(failures + " failure(s)");
process.exit(failures ? 1 : 0);

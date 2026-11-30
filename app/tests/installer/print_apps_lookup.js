// tests/installer/print_apps_lookup.js — prints the PowerShell the control
// script runs to read Windows' Apps list, so the Windows release job can run
// it for real (the node test checks it only by its structure). What it says
// goes, as the installer reads it, to %TEMP%\\finterm-run-0-1.out (its lines)
// and .code (its Done code): the clock is stopped here so the names are known.
// Usage: node print_apps_lookup.js <controlscript.qs>
const fs = require("fs"), vm = require("vm");
let command = "";
const ctx = {
    console: { log() {} },
    Date: { now: () => 0 },
    systemInfo: { kernelType: "winnt" },
    installer: { environmentVariable: n => process.env[n] || "", value: () => "", isCommandLineInstance: () => true,
                 readFile: () => "", fileExists: () => false,
                 execute: (p, a) => { command = a[a.length - 1]; return ["", 0]; } },
};
vm.createContext(ctx);
vm.runInContext(fs.readFileSync(process.argv[2], "utf8"), ctx);
vm.runInContext("registeredInstalls()", ctx);
// As the installer hands it over: IFW replaces each "@<text>@" in the
// arguments with that value (empty for none) — which once cut the lookup's
// @(...) arrays out of it, unseen here.
process.stdout.write(command.replace(/@([^@]*)@/g, ""));

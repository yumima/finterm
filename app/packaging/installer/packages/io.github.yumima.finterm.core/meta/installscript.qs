// installscript.qs -- finterm QtIFW component script
//
// The install's operations: the Start-menu and desktop shortcuts (the
// installer is Windows only). The uninstall is the control script's
// (config/controlscript.qs): IFW's maintenance tool never loads this one.

function Component()
{
    // Nothing to wire up: installing over an installed finterm (the update)
    // and uninstalling are the control script's (config/controlscript.qs) —
    // the maintenance tool loads that one, never this.
    console.log("[finterm] Component()");
}

// ---------------------------------------------------------------------------
// Install: create platform shortcuts
// ---------------------------------------------------------------------------

Component.prototype.createOperations = function()
{
    // The control script refused this install (an installed finterm not
    // updated, one in use, …): throwing here ends it — IFW says the reason
    // and rolls back.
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
};

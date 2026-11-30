// installscript.qs -- finterm QtIFW component script
//
// The install's operations: platform shortcuts (Start Menu, Desktop,
// .desktop entry). The uninstall is the control script's
// (config/controlscript.qs): IFW's maintenance tool never loads this one.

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

    // Uninstalling is the control script's: the maintenance tool loads that
    // one, never this (config/controlscript.qs, "Uninstall").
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

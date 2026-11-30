// Appended by ifw-setup.ps1 (GuiSetup) to app/packaging/installer/config/
// controlscript.qs — `--script` replaces the embedded control script, so the
// real one is run with this after it: it clicks the wizard through as a user
// would and answers its dialogs.

// IFW's own "Error" box (a refused install: its reason is in it and in the
// log) and the wizard's questions, answered as a user stopping would.
["installationError", "TargetDirectoryInUse"].forEach(function(id) { installer.setMessageBoxAutomaticAnswer(id, QMessageBox.Ok); });
installer.setMessageBoxAutomaticAnswer("finterm.install.in_use", QMessageBox.Cancel);
installer.setMessageBoxAutomaticAnswer("finterm.install.not_empty", QMessageBox.No);
installer.setMessageBoxAutomaticAnswer("OverwriteTargetDirectory", QMessageBox.No);

function ciNext(page) { console.log("[ci] " + page); gui.clickButton(buttons.NextButton); }

// (The control script does nothing on the Welcome page: the wizard is up
// first, and the update runs from the Installing page.)
Controller.prototype.IntroductionPageCallback = function() { ciNext("introduction"); };
Controller.prototype.TargetDirectoryPageCallback = function() { ciNext("target " + installer.value("TargetDir")); };
Controller.prototype.ComponentSelectionPageCallback = function() { ciNext("components"); };
Controller.prototype.LicenseAgreementPageCallback = function()
{
    gui.currentPageWidget().AcceptLicenseCheckBox.setChecked(true); // IFW 4.7: packagemanagergui.cpp
    ciNext("license");
};
Controller.prototype.StartMenuDirectoryPageCallback = function() { ciNext("start menu"); };
Controller.prototype.ReadyForInstallationPageCallback = function() { ciNext("ready"); };
Controller.prototype.FinishedPageCallback = function()
{
    console.log("[ci] finished");
    gui.clickButton(buttons.FinishButton);
};
installer.installationFinished.connect(function() { gui.clickButton(buttons.NextButton); });

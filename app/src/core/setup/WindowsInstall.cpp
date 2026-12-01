#include "core/setup/WindowsInstall.h"

#if defined(Q_OS_WIN)

#    include <QCoreApplication>
#    include <QDir>
#    include <QFile>
#    include <QFileInfo>
#    include <QProcess>
#    include <QSaveFile>
#    include <QSettings>

namespace finterm::install::win {

namespace {

/// Where Windows lists what this user installed.
QString apps_key() {
    return QStringLiteral("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall");
}

/// A folder as the registry and the file system may spell it, comparable.
QString folded(const QString& path) {
    QString p = QDir::toNativeSeparators(path.trimmed());
    while (p.endsWith(QLatin1Char('\\')))
        p.chop(1);
    return p.toLower();
}

QString own_folder() {
    return QDir::toNativeSeparators(QCoreApplication::applicationDirPath());
}

/// The Apps entries (their key names) that name this folder.
QStringList own_entries(QSettings& apps) {
    QStringList out;
    const QString own = folded(own_folder());
    for (const QString& id : apps.childGroups())
        if (folded(apps.value(id + QStringLiteral("/InstallLocation")).toString()) == own)
            out << id;
    return out;
}

QString removal_script() {
    return QDir(QDir::tempPath()).filePath(QStringLiteral("finterm-remove-program.ps1"));
}

} // namespace

QString powershell() {
    return QDir::toNativeSeparators(QDir(qEnvironmentVariable("SystemRoot", QStringLiteral("C:\\Windows")))
                                        .filePath(QStringLiteral("System32/WindowsPowerShell/v1.0/powershell.exe")));
}

bool installed() {
    QSettings apps(apps_key(), QSettings::NativeFormat);
    return !own_entries(apps).isEmpty();
}

void claim_uninstall() {
    QSettings apps(apps_key(), QSettings::NativeFormat);
    const QString mine = QStringLiteral("\"%1\" --uninstall --ask")
                             .arg(QDir::toNativeSeparators(QCoreApplication::applicationFilePath()));
    for (const QString& id : own_entries(apps)) {
        if (apps.value(id + QStringLiteral("/UninstallString")).toString() == mine)
            continue;
        apps.setValue(id + QStringLiteral("/UninstallString"), mine);
        // No "Modify" beside it: that would start the wizard's tool.
        apps.remove(id + QStringLiteral("/ModifyPath"));
        apps.setValue(id + QStringLiteral("/NoModify"), 1);
        apps.setValue(id + QStringLiteral("/NoRepair"), 1);
    }
}

QString other_install() {
    QSettings apps(apps_key(), QSettings::NativeFormat);
    QStringList folders;
    // (The names finterm has had in the list: io.github.yumima.finterm until 4.2.1.)
    for (const QString& id : apps.childGroups()) {
        const QString name = apps.value(id + QStringLiteral("/DisplayName")).toString();
        if (name == QLatin1String("finterm") || name == QLatin1String("io.github.yumima.finterm"))
            folders << apps.value(id + QStringLiteral("/InstallLocation")).toString();
    }
    // Where one is without being listed here: machine-wide (before 4.1.0), or
    // the usual per-user folder.
    if (const QString machine = qEnvironmentVariable("ProgramFiles"); !machine.isEmpty())
        folders << machine + QStringLiteral("\\finterm");
    if (const QString user = qEnvironmentVariable("LOCALAPPDATA"); !user.isEmpty())
        folders << user + QStringLiteral("\\Programs\\finterm");
    const QString own = folded(own_folder());
    for (const QString& folder : folders)
        if (!folder.isEmpty() && folded(folder) != own &&
            QFileInfo::exists(QDir(folder).filePath(QStringLiteral("finterm.exe"))))
            return QDir::toNativeSeparators(QDir::cleanPath(folder));
    return {};
}

QString prepare_removal() {
    if (!QFileInfo::exists(powershell()))
        return QStringLiteral("Windows PowerShell is not at %1, and the program folder is removed with it")
            .arg(powershell());
    QFile script(QStringLiteral(":/updater/remove-program.ps1"));
    QSaveFile out(removal_script());
    if (!script.open(QIODevice::ReadOnly) || !out.open(QIODevice::WriteOnly) || out.write(script.readAll()) < 0 ||
        !out.commit())
        return QStringLiteral("the removal script could not be written to %1")
            .arg(QDir::toNativeSeparators(removal_script()));
    // It runs, and in full: a PC whose PowerShell is restricted (a company's
    // policy) cannot rename the folder — said now, with nothing removed yet.
    QProcess probe;
    probe.start(powershell(), {QStringLiteral("-NoProfile"), QStringLiteral("-ExecutionPolicy"),
                               QStringLiteral("Bypass"), QStringLiteral("-Command"),
                               QStringLiteral("if ($ExecutionContext.SessionState.LanguageMode -ne 'FullLanguage') "
                                              "{ exit 3 }; exit 0")});
    if (!probe.waitForFinished(60'000) || probe.exitStatus() != QProcess::NormalExit || probe.exitCode() != 0)
        return QStringLiteral("Windows PowerShell, which removes the program folder, %1")
            .arg(probe.state() == QProcess::NotRunning && probe.exitCode() == 3
                     ? QStringLiteral("is restricted on this PC (a policy)")
                     : QStringLiteral("did not run"));
    return {};
}

bool remove_program_after_exit(const QString& message) {
    QStringList args{QStringLiteral("-NoProfile"),
                     QStringLiteral("-ExecutionPolicy"),
                     QStringLiteral("Bypass"),
                     QStringLiteral("-WindowStyle"),
                     QStringLiteral("Hidden"),
                     QStringLiteral("-File"),
                     QDir::toNativeSeparators(removal_script()),
                     QStringLiteral("-AppPid"),
                     QString::number(QCoreApplication::applicationPid()),
                     QStringLiteral("-InstallDir"),
                     own_folder()};
    if (!message.isEmpty()) {
        // In a file: the text has quotes and dashes a command line would mangle.
        const QString said = QDir(QDir::tempPath())
                                 .filePath(QStringLiteral("finterm-uninstalled-%1.txt")
                                               .arg(QCoreApplication::applicationPid()));
        QSaveFile f(said);
        if (f.open(QIODevice::WriteOnly) && f.write(message.toUtf8()) >= 0 && f.commit())
            args << QStringLiteral("-Message") << QDir::toNativeSeparators(said);
    }
    QProcess p;
    p.setProgram(powershell());
    p.setArguments(args);
    p.setWorkingDirectory(QDir::tempPath()); // not the folder being removed
    return p.startDetached();
}

} // namespace finterm::install::win

#else

namespace finterm::install::win {

QString powershell() {
    return {};
}
bool installed() {
    return false;
}
void claim_uninstall() {}
QString other_install() {
    return {};
}
QString prepare_removal() {
    return QStringLiteral("not on Windows");
}
bool remove_program_after_exit(const QString&) {
    return false;
}

} // namespace finterm::install::win

#endif

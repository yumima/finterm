#include "app/SetupAssistant.h"

#include "ai_chat/HearthService.h"
#include "core/config/AppIdentity.h"
#include "core/config/AppPaths.h"
#include "core/config/ProfileManager.h"
#include "core/logging/Logger.h"
#include "core/setup/DataTransfer.h"
#include "core/setup/Install.h"
#include "core/setup/SetupPaths.h"
#include "core/setup/WindowsInstall.h"
#include "core/util/HostCpu.h"
#include "screens/settings/DataTransferDialog.h"
#include "services/updater/UpdateInstaller.h"
#include "services/updater/UpdateService.h"
#include "storage/secure/SecureStorage.h"
#include "ui/theme/Theme.h"

#include <QApplication>
#include <QCheckBox>
#include <QDateTime>
#include <QDeadlineTimer>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QEventLoop>
#include <QFileDialog>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMessageBox>
#include <QProcess>
#include <QProgressDialog>
#include <QPushButton>
#include <QRegularExpression>
#include <QSettings>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QThread>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

#include <singleapplication.h>

#if defined(FINTERM_HAS_QTDBUS)
#    include <QDBusConnection>
#    include <QDBusInterface>
#    include <QDBusReply>
#endif

#include <cstdio>
#include <memory>
#include <vector>

#ifdef Q_OS_WIN
#    include <windows.h>
#endif

namespace finterm::setup_assistant {

namespace {

/// finterm's look for the windows shown before the app has its theme — the
/// install offer, the uninstall's question and progress, and their message
/// boxes: the first-run setup screen's black and amber, a ticked box green.
/// Set on the application once (the app's own theme replaces it when the
/// app goes on to start).
void use_setup_look() {
    static bool done = false;
    if (done)
        return;
    done = true;
    using namespace ui;
    const QString css = QStringLiteral(
        "QDialog, QMessageBox, QProgressDialog { background:%1; }"
        "QLabel, QCheckBox { color:%2; font-family:%3; font-size:13px; background:transparent; }"
        "QLabel#setupTitle { color:%9; font-size:18px; font-weight:700; letter-spacing:1px; }"
        "QCheckBox { spacing:8px; }"
        "QCheckBox::indicator { width:14px; height:14px; border:1px solid %5; border-radius:2px; background:%6; }"
        "QCheckBox::indicator:checked { background:%7; border-color:%7; }"
        "QCheckBox:disabled { color:%8; }"
        "QPushButton { background:%13; border:1px solid %14; color:%2; border-radius:3px; padding:6px 16px;"
        " font-family:%3; font-size:13px; min-width:70px; }"
        "QPushButton:hover { border-color:%4; color:%4; }"
        "QPushButton:default { background:%4; color:%11; border-color:%4; font-weight:700; }"
        "QPushButton:default:hover { background:%12; color:%11; }"
        "QPushButton:disabled { background:%15; border-color:%16; color:%10; }"
        "QProgressBar { background:%6; border:1px solid %5; border-radius:5px; max-height:10px; }"
        "QProgressBar::chunk { background:%4; border-radius:5px; }"
        "QToolTip { background:%6; color:%2; border:1px solid %5; }")
                            .arg(colors::BG_BASE(), colors::TEXT_PRIMARY(), fonts::DATA_FAMILY, colors::AMBER(),
                                 colors::BORDER_MED(), colors::BG_RAISED(), colors::POSITIVE(),
                                 colors::TEXT_TERTIARY())
                                     .arg(finterm::ui::colors::TEXT_PRIMARY())
                                     .arg(colors::TEXT_DIM())
                                     .arg(colors::TEXT_ON_ACCENT())
                                     .arg(colors::AMBER_HOVER())
                                     .arg(finterm::ui::colors::BG_ACTION()).arg(finterm::ui::colors::BORDER_ACTION())
                                     .arg(finterm::ui::colors::BG_RAISED()).arg(finterm::ui::colors::BORDER_MED());
    qApp->setStyleSheet(css);
}

void print_json(const QJsonObject& o) {
#ifdef Q_OS_WIN
    if (AttachConsole(ATTACH_PARENT_PROCESS)) {
        FILE* console = nullptr;
        // On failure stdout stays where it was: nothing better to print to.
        (void)freopen_s(&console, "CONOUT$", "w", stdout);
    }
#endif
    std::printf("%s\n", QJsonDocument(o).toJson(QJsonDocument::Compact).constData());
    std::fflush(stdout);
}

QJsonObject report(const install::Result& r, const char* action) {
    return QJsonObject{{QStringLiteral("action"), QLatin1String(action)},
                       {QStringLiteral("ok"), r.ok},
                       {QStringLiteral("installed"), r.installed},
                       {QStringLiteral("done"), QJsonArray::fromStringList(r.done)},
                       {QStringLiteral("error"), r.error},
                       {QStringLiteral("warning"), r.warning}};
}

/// The arguments the installed copy is started with: this run's profile.
QStringList profile_args() {
    const QString p = ProfileManager::instance().active();
    return p == QLatin1String("default") ? QStringList() : QStringList{QStringLiteral("--profile"), p};
}

/// What the installer did, appended to <logs>/install.log: it runs before the
/// app's log file is set, and hands over to the installed copy right after.
void log_install(const install::Result& r) {
    const QString dir = AppPaths::logs();
    QDir().mkpath(dir);
    QFile f(QDir(dir).filePath(QStringLiteral("install.log")));
    if (!f.open(QIODevice::Append | QIODevice::Text))
        return;
    const QString when = QDateTime::currentDateTime().toString(Qt::ISODate);
    f.write(QStringLiteral("%1 %2 %3%4\n")
                .arg(when, r.ok ? QStringLiteral("ok") : QStringLiteral("FAILED"), r.done.join(QStringLiteral("; ")),
                     (r.error.isEmpty() ? QString() : QStringLiteral(" — ") + r.error) +
                         (r.warning.isEmpty() ? QString() : QStringLiteral(" — warning: ") + r.warning))
                .toUtf8());
}

/// The profile has data (an account database) — where AppPaths keeps it,
/// whichever layout it is on.
bool has_data() {
    return QFileInfo::exists(QDir(AppPaths::data()).filePath(QStringLiteral("auth.db")));
}

QString favourite_label() {
#if defined(Q_OS_MACOS)
    return QStringLiteral("Keep in the Dock");
#else
    return QStringLiteral("Add to favourites (the dock)");
#endif
}

/// A disk image the package runs from goes away once this process has exited.
void eject_disk_image_later(const QString& package) {
#if defined(Q_OS_MACOS)
    if (!package.startsWith(QLatin1String("/Volumes/")))
        return;
    const QString volume = package.section(QLatin1Char('/'), 0, 2);
    QProcess::startDetached(
        QStringLiteral("/bin/sh"),
        {QStringLiteral("-c"), QStringLiteral("sleep 4; /usr/bin/hdiutil detach \"$0\" -quiet"), volume});
#else
    Q_UNUSED(package);
#endif
}

/// What runs on finterm's data, said: a profile's database lock, or a process
/// running from the data folder — the Python daemon and other children of an
/// instance (AppPaths::root_user). Empty when nothing does.
QString data_user() {
    return AppPaths::root_user(AppPaths::root());
}

/// Before an uninstall: every finterm still open is asked to quit as a whole
/// (--quit: each window saves), in every profile — a profile is its own
/// single instance — and waited for, with its Python helpers. As the Windows
/// uninstaller does; without it a finterm open in another profile made the
/// uninstall refuse, after the window that asked for it had already closed.
/// What each was asked and answered ("profile x: quit: taken, closed"), for
/// the report when one is still there.
QStringList close_running_finterms() {
    const QString exe = QCoreApplication::applicationFilePath();
    // This process holds its own profile's place when the window that started
    // it has gone (--wait-for-pid): it cannot ask itself.
    const auto* app = qobject_cast<SingleApplication*>(QCoreApplication::instance());
    const QString own = app && app->isPrimary() ? ProfileManager::instance().active() : QString();
    std::vector<std::unique_ptr<QProcess>> asked;
    for (const QString& profile : ProfileManager::instance().list_profiles()) {
        if (profile == own)
            continue;
        auto p = std::make_unique<QProcess>();
        p->setProcessChannelMode(QProcess::MergedChannels);
        p->setProperty("profile", profile);
        p->start(exe, {QStringLiteral("--profile"), profile, QStringLiteral("--quit")});
        asked.push_back(std::move(p));
    }
    // --quit returns when that finterm has gone, or nothing runs (45 s at
    // most: 30 for one still starting to take it, 15 to close) — all of them
    // together, not one after another.
    const QDeadlineTimer closed(50'000);
    QStringList answers;
    for (const auto& p : asked) {
        const bool finished = p->waitForFinished(static_cast<int>(closed.remainingTime()));
        // Its "quit: …" line (the last one: Qt may warn before it).
        const QStringList lines = QString::fromUtf8(p->readAll()).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
        const qsizetype at = lines.lastIndexOf(QRegularExpression(QStringLiteral("^quit: .*")));
        QString answer = at >= 0 ? lines.at(at).trimmed()
                         : p->error() == QProcess::FailedToStart ? QStringLiteral("%1 could not be started").arg(exe)
                         : !finished ? QStringLiteral("no answer in 50 s")
                                     : QStringLiteral("ended with %1 and said: %2")
                                           .arg(p->exitCode())
                                           .arg(lines.isEmpty() ? QStringLiteral("nothing") : lines.last().left(160));
        answers << QStringLiteral("profile %1: %2").arg(p->property("profile").toString(), answer);
    }
    // A finterm that had an update staged puts it in place as it quits: that
    // is waited for (the uninstall removes the result), as are the Python
    // helpers of each.
    const QDeadlineTimer settled(60'000);
    while ((services::update_install::helper_in_flight() || !data_user().isEmpty()) && !settled.hasExpired())
        QThread::msleep(250);
    return answers;
}

QString ai_chat_engine_program() {
    return HearthService::program();
}

/// hearth's own uninstall (it is an app of its own, which other programs
/// may use: removed only when asked).
QStringList remove_engine(bool* ok) {
    const QString program = ai_chat_engine_program();
    if (program.isEmpty()) {
        *ok = true;
        return {QStringLiteral("no local AI engine (hearth) to remove")};
    }
    QProcess p;
    p.start(program, {QStringLiteral("uninstall"), QStringLiteral("--yes")});
    *ok = p.waitForFinished(300'000) && p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0;
    if (*ok)
        return {QStringLiteral("removed the local AI engine (hearth)")};
    return {QStringLiteral("could not remove the local AI engine (hearth): ") +
            QString::fromUtf8(p.readAllStandardError()).trimmed().left(200)};
}

/// The user's data, all of it: every saved key in the system keyring (every
/// profile, Start fresh's backups), the data folder with every profile, the
/// backups beside it, an older build's folder, and the settings.
QStringList remove_all_data(bool* ok) {
    QStringList done;
    *ok = true;
    if (const auto r = SecureStorage::instance().remove_everything(); r.is_err()) {
        *ok = false;
        done << QStringLiteral("could not remove every saved key from the system keyring (%1)")
                    .arg(QString::fromStdString(r.error()));
    } else {
        done << QStringLiteral("removed %1 saved key(s) from the system keyring").arg(r.value());
    }
    const QString root = AppPaths::root();
    for (const QString& dir : {root, QDir::cleanPath(root) + QStringLiteral("-backups"), AppPaths::legacy_root_path()}) {
        if (!QFileInfo::exists(dir))
            continue;
        if (QDir(dir).removeRecursively()) {
            done << QStringLiteral("removed ") + QDir::toNativeSeparators(dir);
        } else {
            *ok = false;
            done << QStringLiteral("could not remove ") + QDir::toNativeSeparators(dir);
        }
    }
    // The settings, the keyring's file fallback (no Secret Service) and an
    // older build's stores of both.
    const std::pair<const char*, const char*> stores[] = {
        {AppIdentity::kOrg, AppIdentity::kApp},             {AppIdentity::kOrg, AppIdentity::kAppSecure},
        {AppIdentity::kOrgLegacy, AppIdentity::kAppLegacy}, {AppIdentity::kOrgLegacy, AppIdentity::kAppSecureLegacy},
        {AppIdentity::kOrgLegacy, AppIdentity::kAppSecure}};
    for (const auto& [org, app] : stores) {
        QSettings settings(QString::fromLatin1(org), QString::fromLatin1(app));
        const QString file = settings.fileName();
        settings.clear();
        settings.sync();
        if (QFileInfo(file).isFile())
            QFile::remove(file);
    }
    done << QStringLiteral("removed the settings");
    return done;
}

#if !defined(Q_OS_WIN)
/// A desktop notification (Linux, org.freedesktop.Notifications): its id, or
/// 0 when there is no notification service. `replaces` updates an earlier one.
/// The uninstall speaks this way because it runs in a helper started as
/// finterm closes: on Wayland the helper's own window opens unfocused, BEHIND
/// whatever has focus — the "uninstalled" box was seen only by chance, later.
quint32 desktop_notify(const QString& summary, const QString& body, bool warning, quint32 replaces = 0) {
#if defined(FINTERM_HAS_QTDBUS)
    QDBusInterface bus(QStringLiteral("org.freedesktop.Notifications"), QStringLiteral("/org/freedesktop/Notifications"),
                       QStringLiteral("org.freedesktop.Notifications"), QDBusConnection::sessionBus());
    if (!bus.isValid())
        return 0;
    bus.setTimeout(5'000); // a hung notification service must not hold the uninstall
    // A server with body markup reads "&" and "<" (a path, an error) as markup.
    const QDBusReply<QStringList> caps = bus.call(QStringLiteral("GetCapabilities"));
    const bool markup = caps.isValid() && caps.value().contains(QStringLiteral("body-markup"));
    const QDBusReply<uint> id = bus.call(
        QStringLiteral("Notify"), QStringLiteral("finterm"), replaces,
        warning ? QStringLiteral("dialog-warning") : QStringLiteral("dialog-information"), summary,
        markup ? body.toHtmlEscaped() : body,
        QStringList{}, QVariantMap{{QStringLiteral("urgency"), QVariant::fromValue(uchar(warning ? 2 : 1))}},
        int(-1));
    return id.isValid() ? id.value() : 0;
#else
    Q_UNUSED(summary);
    Q_UNUSED(body);
    Q_UNUSED(warning);
    Q_UNUSED(replaces);
    return 0;
#endif
}

/// What the in-app uninstall did, said once it is done (its window is gone):
/// as a notification (replacing the "Uninstalling…" one, `notice`, if any),
/// else — no notification service — a box.
void tell_uninstalled(const install::Result& r, bool data_removed, const QString& root, quint32 notice) {
    QString text;
    if (!r.ok) {
        text = QStringLiteral("finterm could not be uninstalled completely: %1.").arg(r.error);
    } else if (data_removed) {
        text = QStringLiteral("finterm is uninstalled, with its Python tools and all your data.");
    } else {
        text = QStringLiteral("finterm is uninstalled, with its Python tools. Your data is kept in %1 — delete that "
                              "folder to remove it too.")
                   .arg(QDir::toNativeSeparators(root));
    }
    if (desktop_notify(r.ok ? QStringLiteral("finterm is uninstalled")
                                      : QStringLiteral("finterm could not be uninstalled completely"),
                                 text, !r.ok, notice))
        return;
    use_setup_look();
    QMessageBox box(r.ok ? QMessageBox::Information : QMessageBox::Warning, QStringLiteral("finterm"), text);
    box.exec();
}
#endif

/// Linux: this package is a download (in the Downloads folder, where a
/// browser saves it — not when that is the home folder itself) — then, once
/// installed and started from its place, it goes to the Trash (recoverable),
/// as an app copied into place leaves nothing behind.
bool is_download(const install::Env& env) {
#if defined(Q_OS_LINUX)
    if (env.package.isEmpty())
        return false;
    const QString downloads =
        QFileInfo(QStandardPaths::writableLocation(QStandardPaths::DownloadLocation)).canonicalFilePath();
    const QString home = QFileInfo(QDir::homePath()).canonicalFilePath();
    return !downloads.isEmpty() && downloads != home &&
           QFileInfo(QFileInfo(env.package).canonicalFilePath()).absolutePath() == downloads;
#else
    Q_UNUSED(env);
    return false;
#endif
}

enum class Choice { Install, OpenInstalled, RunThis, Quit };

struct Answer {
    Choice choice = Choice::Quit;
    bool favourite = true;
    bool favourite_offered = false; ///< the checkbox was shown
    QString import_file; ///< an exported data file to start with ("" = none)
    bool trash_download = false; ///< Linux: the downloaded file goes to the Trash once installed (ticked)
};

Answer ask(const install::Env& env, const install::State& st, bool running_now) {
    using install::Found;
    use_setup_look();
    QDialog dlg;
    dlg.setWindowTitle(QStringLiteral("finterm %1").arg(env.version));
    dlg.setMinimumWidth(520);
    auto* lay = new QVBoxLayout(&dlg);
    lay->setContentsMargins(24, 20, 24, 16);
    lay->setSpacing(12);

    const QString where = QDir::toNativeSeparators(st.path);
    QString title, text, primary;
    switch (st.found) {
        case Found::Nothing:
            title = QStringLiteral("Install finterm %1").arg(env.version);
            text = QStringLiteral("finterm is not installed yet. Installing puts it in %1 and adds it to your "
                                  "applications.")
                       .arg(where);
            primary = QStringLiteral("Install");
            break;
        case Found::Unknown:
            title = QStringLiteral("Replace the installed finterm?");
            text = QStringLiteral("finterm is installed in %1, but its version can't be told (it was not installed by "
                                  "this installer). If it is newer than %2, replacing it means going back to an older "
                                  "version.")
                       .arg(where, env.version);
            primary = QStringLiteral("Replace It");
            break;
        case Found::Older:
            title = QStringLiteral("Update finterm to %1").arg(env.version);
            text =
                QStringLiteral("finterm %1 is installed in %2. Updating replaces it and keeps the version it replaces "
                               "beside it.")
                    .arg(st.version, where);
            primary = QStringLiteral("Update");
            break;
        case Found::Same:
            title = QStringLiteral("finterm %1 is installed").arg(env.version);
            text = QStringLiteral("This version is already installed in %1.").arg(where);
            primary = QStringLiteral("Open Installed");
            break;
        case Found::Newer:
            title = QStringLiteral("A newer finterm is installed");
            text = QStringLiteral("finterm %1 is installed in %2; this download is %3, which is older.")
                       .arg(st.version, where, env.version);
            primary = QStringLiteral("Open finterm %1").arg(st.version);
            break;
    }
#if defined(Q_OS_MACOS)
    // One download for every Mac: say which processor it found and runs on.
    if (st.found != Found::Newer && st.found != Found::Same)
        text += QStringLiteral("\n\nThis Mac has %1 processor: finterm and its Python tools are set up for it.")
                    .arg(util::host_cpu_label() == QLatin1String("Intel") ? QStringLiteral("an Intel")
                                                                         : QStringLiteral("an Apple Silicon"));
#endif
    if (running_now)
        text += QStringLiteral("\n\nfinterm is running now: quit it to use the installed version.");
    if (has_data() && st.found != Found::Newer)
        text += QStringLiteral("\n\nYour data is kept, and brought up to date (a copy is made first) when it needs "
                               "to be.");
#if defined(Q_OS_LINUX)
    if (st.foreign_launcher && st.found != Found::Newer)
        text += QStringLiteral("\n\nThere is already a finterm launcher (from a source checkout). It is kept as "
                               "finterm.desktop.bak.");
#endif

    auto* head = new QLabel(title);
    head->setObjectName(QStringLiteral("setupTitle"));
    lay->addWidget(head);
    auto* body = new QLabel(text);
    body->setWordWrap(true);
    lay->addWidget(body);

    const bool installing = st.found != Found::Same && st.found != Found::Newer;
    QCheckBox* favourite = nullptr;
    if (installing && st.found == Found::Nothing && !install::favourite_offered()) {
        favourite = new QCheckBox(favourite_label());
        favourite->setChecked(true);
        lay->addWidget(favourite);
    }
    // The downloaded file is done with once installed: to the Trash
    // (recoverable), unless the user keeps it.
    QCheckBox* trash = nullptr;
    if (is_download(env) && st.found != Found::Newer) {
        trash = new QCheckBox(QStringLiteral("Move the downloaded file to the Trash once finterm is installed"));
        trash->setChecked(true);
        trash->setToolTip(QDir::toNativeSeparators(env.package));
        lay->addWidget(trash);
    }
    // A new computer: start from the data exported on the old one.
    QCheckBox* import = nullptr;
    QString import_file;
    if (!has_data() && st.found != Found::Newer) {
        import = new QCheckBox(QStringLiteral("Start with my data from an exported file…"));
        lay->addWidget(import);
        QObject::connect(import, &QCheckBox::toggled, &dlg, [&dlg, import, &import_file](bool on) {
            if (!on) {
                import_file.clear();
                import->setText(QStringLiteral("Start with my data from an exported file…"));
                return;
            }
            const QString f = QFileDialog::getOpenFileName(&dlg, QStringLiteral("Exported finterm data"),
                                                           QDir::homePath(), QStringLiteral("finterm data (*.tar.gz)"));
            const QString problem = f.isEmpty() ? QString() : screens::data_transfer_dialog::check_file(&dlg, f);
            if (f.isEmpty() || !problem.isEmpty()) {
                if (!problem.isEmpty())
                    QMessageBox::warning(&dlg, QStringLiteral("finterm"),
                                         QStringLiteral("This file can't be imported: %1.").arg(problem));
                QSignalBlocker block(import);
                import->setChecked(false);
                return;
            }
            import_file = f;
            import->setText(QStringLiteral("Start with my data from %1").arg(QFileInfo(f).fileName()));
        });
    }

    auto* buttons = new QDialogButtonBox;
    QPushButton* main_btn = buttons->addButton(primary, QDialogButtonBox::AcceptRole);
    QPushButton* reinstall = nullptr;
    if (st.found == Found::Same)
        reinstall = buttons->addButton(QStringLiteral("Install Again"), QDialogButtonBox::ActionRole);
    // With finterm already running, this process can only hand over to it.
    QPushButton* run_this = buttons->addButton(running_now ? QStringLiteral("Open the Running finterm")
                                                           : QStringLiteral("Run Without Installing"),
                                               QDialogButtonBox::ActionRole);
    QPushButton* quit = buttons->addButton(QStringLiteral("Quit"), QDialogButtonBox::RejectRole);
    main_btn->setDefault(true);
    lay->addWidget(buttons);

    Answer a;
    QObject::connect(main_btn, &QPushButton::clicked, &dlg, [&] {
        a.choice = installing ? Choice::Install : Choice::OpenInstalled;
        dlg.accept();
    });
    if (reinstall)
        QObject::connect(reinstall, &QPushButton::clicked, &dlg, [&] {
            a.choice = Choice::Install;
            dlg.accept();
        });
    QObject::connect(run_this, &QPushButton::clicked, &dlg, [&] {
        a.choice = Choice::RunThis;
        dlg.accept();
    });
    QObject::connect(quit, &QPushButton::clicked, &dlg, &QDialog::reject);
    dlg.exec();
    a.favourite = favourite && favourite->isChecked();
    a.favourite_offered = favourite != nullptr;
    a.import_file = import && import->isChecked() ? import_file : QString();
    a.trash_download = trash && trash->isChecked();
    return a;
}

/// The uninstall's question — the same on every system. `where`: the install.
/// `shared_with`: another install that uses the same data and Python tools
/// (Windows), which are then kept and not asked about.
struct UninstallChoice {
    bool go = false;
    bool data = false;
    bool engine = false;
};

UninstallChoice ask_uninstall(QWidget* parent, const QString& where, const QString& shared_with) {
    if (!parent) // on its own (Windows, from Settings › Apps): inside the app, the app's theme is there
        use_setup_look();
    QDialog dlg(parent);
    dlg.setWindowTitle(QStringLiteral("Uninstall finterm"));
    dlg.setMinimumWidth(520);
    auto* lay = new QVBoxLayout(&dlg);
    lay->setContentsMargins(24, 20, 24, 16);
    lay->setSpacing(12);
    if (!parent) { // (inside the app the window's title says it, and the app's theme has no such heading)
        auto* head = new QLabel(QStringLiteral("Uninstall finterm"));
        head->setObjectName(QStringLiteral("setupTitle"));
        lay->addWidget(head);
    }
#if defined(Q_OS_WIN)
    const QString with = QStringLiteral("its shortcuts");
#elif defined(Q_OS_MACOS)
    const QString with = QStringLiteral("its launcher and its Dock tile");
#else
    const QString with = QStringLiteral("its launcher and its favourite");
#endif
    auto* body = new QLabel(
        shared_with.isEmpty()
            ? QStringLiteral("This removes finterm from %1, %2, and the Python tools and downloads it set up (about "
                             "8 GB).\n\nYour data — accounts, portfolios, settings and saved keys — stays in %3 "
                             "unless you tick below.")
                  .arg(QDir::toNativeSeparators(where), with, QDir::toNativeSeparators(AppPaths::root()))
            : QStringLiteral("This removes finterm from %1, and %2.\n\nAnother finterm is installed in %3 and uses "
                             "the same data and Python tools: both are kept.")
                  .arg(QDir::toNativeSeparators(where), with, QDir::toNativeSeparators(shared_with)));
    body->setWordWrap(true);
    lay->addWidget(body);
    QCheckBox* data = nullptr;
    if (shared_with.isEmpty()) {
        data = new QCheckBox(QStringLiteral("Also delete my data, in every profile (this can't be undone)"));
        lay->addWidget(data);
    }
    QCheckBox* engine = nullptr;
    if (!ai_chat_engine_program().isEmpty()) {
        engine = new QCheckBox(QStringLiteral("Also remove the local AI engine (hearth) — other programs may use it"));
        lay->addWidget(engine);
    }
    auto* buttons = new QDialogButtonBox;
    QPushButton* go = buttons->addButton(QStringLiteral("&Uninstall"), QDialogButtonBox::DestructiveRole);
    QPushButton* cancel = buttons->addButton(QDialogButtonBox::Cancel);
    cancel->setDefault(true);
    lay->addWidget(buttons);
    QObject::connect(go, &QPushButton::clicked, &dlg, &QDialog::accept);
    QObject::connect(cancel, &QPushButton::clicked, &dlg, &QDialog::reject);
    UninstallChoice choice;
    choice.go = dlg.exec() == QDialog::Accepted;
    choice.data = choice.go && data && data->isChecked();
    choice.engine = choice.go && engine && engine->isChecked();
    return choice;
}

#if defined(Q_OS_WIN)
/// Windows: `finterm.exe --uninstall` — what Settings › Apps starts (--ask:
/// the question first, a window while it works, the outcome said at the end),
/// and the command line's (no window; the report is printed).
///
/// The same steps as elsewhere, in the order Windows allows: every finterm
/// closed (all profiles), the Python tools removed, the data only when asked
/// — and last, once this process has exited, the program's own folder, its
/// shortcuts and its Apps entry (install::win). With another finterm
/// installed, which shares the data and the tools, both are kept.
int uninstall_on_windows(const QStringList& args) {
    const bool ask = args.contains(QStringLiteral("--ask"));
    if (ask)
        use_setup_look();
    bool remove_data = args.contains(QStringLiteral("--remove-data"));
    bool remove_hearth = args.contains(QStringLiteral("--remove-hearth"));
    const QString root = AppPaths::root();
    install::Result r;
    r.installed = QDir::toNativeSeparators(QCoreApplication::applicationDirPath());
    bool data_removed = false;
    const auto ended = [&]() {
        if (!data_removed)
            log_install(r); // (into the data folder: not when that is gone)
        QJsonObject o = report(r, "uninstall");
        if (!data_removed)
            o[QStringLiteral("data_kept")] = QDir::toNativeSeparators(root);
        print_json(o);
        return r.ok ? 0 : 1;
    };
    const auto refused = [&](const QString& why) {
        r.ok = false;
        r.error = why;
        if (ask)
            QMessageBox::warning(nullptr, QStringLiteral("finterm"),
                                 QStringLiteral("finterm was not uninstalled: %1.").arg(why));
        return ended();
    };
    if (!install::win::installed())
        return refused(QStringLiteral("this finterm is not an installed copy (Settings › Apps does not list %1)")
                           .arg(r.installed));
    // Before anything is removed: what removes the program at the end is there.
    if (const QString why = install::win::prepare_removal(); !why.isEmpty())
        return refused(why);
    const QString other = install::win::other_install();
    if (ask) {
        const UninstallChoice choice = ask_uninstall(nullptr, r.installed, other);
        if (!choice.go)
            return 0;
        remove_data = choice.data;
        remove_hearth = choice.engine;
    }

    // What stays although it was to go: said at the end, and the exit code.
    QStringList stayed;
    const auto work = [&]() -> bool {
        const QStringList asked = close_running_finterms();
        if (services::update_install::helper_in_flight()) {
            // (An update being put in place replaces the files this removes.)
            r.error = QStringLiteral("an update of finterm is still being put in place — uninstall again in a minute");
            return false;
        }
        if (!other.isEmpty()) {
            r.done << QStringLiteral("kept the data and the Python tools: %1 uses them too").arg(other);
        } else if (const QString user = data_user(); !user.isEmpty()) {
            r.error = QStringLiteral("%1 still uses finterm's data and did not close when asked — quit it, "
                                     "then uninstall again (asked: %2)")
                          .arg(user, asked.isEmpty() ? QStringLiteral("nobody: no other profile is listed")
                                                     : asked.join(QStringLiteral("; ")));
            return false;
        } else {
            bool runtime_ok = true;
            r.done << install::remove_runtime(root, &runtime_ok);
            if (!runtime_ok)
                stayed << QStringLiteral("some of the Python tools could not be removed (a file is open) and stay in "
                                         "%1")
                              .arg(QDir::toNativeSeparators(root));
            // The data only once the Python tools have gone, as elsewhere.
            if (remove_data && runtime_ok) {
                bool ok = true;
                r.done << remove_all_data(&ok);
                data_removed = ok;
                if (!ok)
                    stayed << QStringLiteral("some of your data could not be removed (a file is open, or a saved key "
                                             "could not be cleared) and stays in %1")
                                  .arg(QDir::toNativeSeparators(root));
            } else if (remove_data) {
                stayed << QStringLiteral("your data was not deleted (it goes once the Python tools have)");
            }
        }
        if (remove_hearth) {
            bool ok = true;
            r.done << remove_engine(&ok);
            if (!ok)
                stayed << QStringLiteral("the local AI engine (hearth) could not be removed");
        }
        return true;
    };
    bool go = false;
    if (ask) {
        // It takes a while (about 8 GB of small files): a window that says so,
        // the work beside it.
        QProgressDialog busy(QStringLiteral("Uninstalling finterm — closing it and removing what it set up…"),
                             QString(), 0, 0);
        busy.setWindowTitle(QStringLiteral("finterm"));
        busy.setCancelButton(nullptr);
        busy.setMinimumDuration(0);
        busy.setWindowFlag(Qt::WindowCloseButtonHint, false);
        QEventLoop loop;
        QFutureWatcher<bool> done;
        QObject::connect(&done, &QFutureWatcher<bool>::finished, &loop, &QEventLoop::quit);
        done.setFuture(QtConcurrent::run(work));
        busy.show();
        loop.exec(QEventLoop::ExcludeUserInputEvents); // (not closed by Esc while it works)
        go = done.result();
    } else {
        go = work();
    }
    if (!go)
        return refused(r.error);

    // (What stayed is said after it: then no more is claimed than the program.)
    QString said =
        !stayed.isEmpty() ? QStringLiteral("finterm's program is uninstalled.")
        : data_removed    ? QStringLiteral("finterm is uninstalled, with its Python tools and all your data.")
        : other.isEmpty()
            ? QStringLiteral("finterm is uninstalled, with its Python tools. Your data is kept in %1 — delete that "
                             "folder to remove it too.")
                  .arg(QDir::toNativeSeparators(root))
            : QStringLiteral("finterm is uninstalled from %1. The finterm in %2 uses the same data and Python "
                             "tools: both are kept.")
                  .arg(r.installed, other);
    if (!stayed.isEmpty())
        said += QStringLiteral("\n\nBut: ") + stayed.join(QStringLiteral("; ")) + QStringLiteral(".");
    if (!install::win::remove_program_after_exit(ask || args.contains(QStringLiteral("--notify")) ? said : QString()))
        return refused(QStringLiteral("the removal of %1 could not be started (Windows PowerShell did not start); "
                                      "what finterm set up is removed, the program is still installed")
                           .arg(r.installed));
    r.done << QStringLiteral("%1, its shortcuts and its Settings › Apps entry go once this process has exited")
                  .arg(r.installed);
    r.ok = stayed.isEmpty();
    r.error = stayed.join(QStringLiteral("; "));
    return ended();
}
#endif

} // namespace

int handle_command_line() {
    const QStringList args = QCoreApplication::arguments();
    if (args.contains(QStringLiteral("--install"))) {
        install::Options opt;
        // Offered on a first install only (an update shows no such choice).
        const auto env = install::current_env();
        const bool first = install::state(env).found == install::Found::Nothing;
        opt.favourite = first && !args.contains(QStringLiteral("--no-favourite"));
        opt.favourite_offered = first;
        opt.replace_unknown = args.contains(QStringLiteral("--replace"));
        install::Result r;
        // (As the dialog: an update being put in place may have the package half replaced.)
        if (services::update_install::helper_in_flight())
            r.error = QStringLiteral("an update of finterm is being put in place — install again in a minute");
        else
            r = install::install(env, opt);
        log_install(r);
        print_json(report(r, "install"));
        return r.ok ? 0 : 1;
    }
    // Windows: what the uninstaller has finterm itself do before it removes
    // the program (the maintenance tool's control script runs
    // `finterm.exe --uninstall-support …`). Here rather than in that script
    // so it is the installed version's: an in-place update carries the
    // maintenance tool forward as it was, and an uninstall written into it
    // stayed the version the wizard once installed. The same steps as
    // --uninstall below, without the program itself:
    //   every finterm closed (all profiles), the Python tools removed, the
    //   data only with --remove-data.
    // (Not run for an update's uninstall, or with another install on the
    // machine: those keep all of it, and the script only closes its own.)
    // --report FILE: one word per line for the script — "in-use",
    // "runtime-stayed", "data-stayed"; empty when all of it was done.
    if (args.contains(QStringLiteral("--uninstall-support"))) {
        const QString root = AppPaths::root();
        QStringList stayed, done;
        const QStringList asked = close_running_finterms();
        if (const QString user = data_user(); !user.isEmpty()) {
            stayed << QStringLiteral("in-use");
            done << user + QStringLiteral(" still uses finterm's data") << asked;
        } else {
            bool runtime_ok = true;
            done << install::remove_runtime(root, &runtime_ok);
            if (!runtime_ok)
                stayed << QStringLiteral("runtime-stayed");
            if (args.contains(QStringLiteral("--remove-data"))) {
                // (Only once the Python tools have gone, as --uninstall.)
                bool data_ok = false;
                if (runtime_ok)
                    done << remove_all_data(&data_ok);
                if (!data_ok)
                    stayed << QStringLiteral("data-stayed");
            }
        }
        const qsizetype at = args.indexOf(QStringLiteral("--report"));
        if (at >= 0 && at + 1 < args.size()) {
            QFile report(args.at(at + 1));
            if (report.open(QIODevice::WriteOnly | QIODevice::Truncate))
                report.write(stayed.join(QLatin1Char('\n')).toLatin1() + '\n');
        }
        print_json(QJsonObject{{QStringLiteral("action"), QStringLiteral("uninstall-support")},
                               {QStringLiteral("ok"), stayed.isEmpty()},
                               {QStringLiteral("stayed"), QJsonArray::fromStringList(stayed)},
                               {QStringLiteral("done"), QJsonArray::fromStringList(done)}});
        return stayed.isEmpty() ? 0 : 1;
    }
    if (args.contains(QStringLiteral("--uninstall"))) {
#if defined(Q_OS_WIN)
        return uninstall_on_windows(args);
#else
        const bool remove_data = args.contains(QStringLiteral("--remove-data"));
        const bool remove_hearth = args.contains(QStringLiteral("--remove-hearth"));
        const bool notify = args.contains(QStringLiteral("--notify"));
        const QString root = AppPaths::root();
        install::Result r;
        bool data_removed = false;
        const auto failed = [&r](const QStringList& lines) {
            const QStringList bad = lines.filter(QStringLiteral("could not"));
            if (bad.isEmpty())
                return;
            r.ok = false;
            r.error += (r.error.isEmpty() ? QString() : QStringLiteral("; ")) + bad.join(QStringLiteral("; "));
        };
        quint32 notice = 0; // the "Uninstalling…" notification, replaced by the result
        const QStringList asked = close_running_finterms();
        if (services::update_install::helper_in_flight()) {
            // (An update being put in place replaces the files this removes.)
            r.error = QStringLiteral("an update of finterm is still being put in place — uninstall again in a minute");
        } else if (const QString user = data_user(); !user.isEmpty()) {
            r.error = QStringLiteral("%1 still uses finterm's data and did not close when asked — quit it, "
                                     "then uninstall again (asked: %2)")
                          .arg(user, asked.isEmpty() ? QStringLiteral("nobody: no other profile is listed")
                                                     : asked.join(QStringLiteral("; ")));
        } else {
            // Said once it will really happen: the work takes a while.
            if (notify)
                notice = desktop_notify(QStringLiteral("Uninstalling finterm"),
                                        QStringLiteral("Removing the program, its Python tools%1…")
                                            .arg(remove_data ? QStringLiteral(" and your data") : QString()),
                                        false);
            r = install::uninstall(install::current_env());
            // The rest only once the program is gone: an install left in place
            // keeps the Python tools it runs on.
            if (r.ok) {
                bool runtime_ok = true;
                const QStringList runtime = install::remove_runtime(root, &runtime_ok);
                r.done << runtime;
                failed(runtime);
                if (remove_hearth) {
                    bool ok = true;
                    const QStringList engine = remove_engine(&ok);
                    r.done << engine;
                    failed(engine);
                }
                // The data, when asked — whatever came of hearth, which is its own app.
                if (remove_data && runtime_ok) {
                    bool ok = true;
                    const QStringList data = remove_all_data(&ok);
                    r.done << data;
                    failed(data);
                    data_removed = ok;
                } else if (remove_data) {
                    r.error += QStringLiteral("; your data was not deleted (it goes once the Python tools have)");
                }
            }
        }
        if (!data_removed)
            log_install(r); // (into the data folder: not when that is gone)
        QJsonObject o = report(r, "uninstall");
        if (!data_removed)
            o[QStringLiteral("data_kept")] = QDir::toNativeSeparators(root);
        print_json(o);
        if (notify)
            tell_uninstalled(r, data_removed, root, notice);
        return r.ok ? 0 : 1;
#endif
    }
    return -1;
}

void offer_uninstall(QWidget* parent) {
#if defined(Q_OS_WIN)
    // Its own process asks and does it (as Settings › Apps starts it), with
    // this finterm among those it closes.
    if (!QProcess::startDetached(QCoreApplication::applicationFilePath(),
                                 {QStringLiteral("--uninstall"), QStringLiteral("--ask")}, QDir::tempPath()))
        QMessageBox::warning(parent, QStringLiteral("finterm"),
                             QStringLiteral("The uninstall could not be started. Use Settings › Apps › finterm › "
                                            "Uninstall."));
#else
    const install::Env env = install::current_env();
    const install::State st = install::state(env);
    if (!st.running_installed)
        return;
    const UninstallChoice choice = ask_uninstall(parent, st.path, QString());
    if (!choice.go)
        return;
    // The installed copy does it once this one has gone (--wait-for-pid):
    // nothing of finterm may run while its Python and data are removed.
    QStringList args{QStringLiteral("--uninstall"), QStringLiteral("--notify")};
    if (choice.data)
        args << QStringLiteral("--remove-data");
    if (choice.engine)
        args << QStringLiteral("--remove-hearth");
    if (!install::launch_installed(st.path, args + profile_args())) {
        QMessageBox::warning(parent, QStringLiteral("finterm"),
                             QStringLiteral("The uninstall could not be started. From a terminal: %1 --uninstall")
                                 .arg(QDir::toNativeSeparators(st.path)));
        return;
    }
    services::UpdateService::instance().hold_apply(); // a staged update is not put in place under the uninstall
    QCoreApplication::quit();
#endif
}

bool offer(bool another_running) {
    if (QCoreApplication::arguments().contains(QStringLiteral("--portable")) ||
        QCoreApplication::arguments().contains(QStringLiteral("--selftest")) ||
        QCoreApplication::arguments().contains(QStringLiteral("--videotest")))
        return true;
    // An update (or rollback) being put in place: not now — the package may
    // be half replaced; the updater's own start check says what is going on.
    if (services::update_install::helper_in_flight())
        return true;
    const install::Env env = install::current_env();
    const install::State st = install::state(env);
    if (st.running_installed) {
        install::refresh_launcher(env);
        install::record_running_install(env);
        return true;
    }
    if (!install::should_offer(env, st))
        return true;

    const Answer a = ask(env, st, another_running);
    if (a.choice == Choice::Quit)
        return false;
    // Done by whichever copy starts next (this one, or the installed one),
    // before anything opens a database.
    if (!a.import_file.isEmpty())
        if (const QString err = data_transfer::schedule_import(setup_paths::current_where(), a.import_file);
            !err.isEmpty())
            QMessageBox::warning(nullptr, QStringLiteral("finterm"),
                                 QStringLiteral("Could not import %1: %2.").arg(a.import_file, err));
    bool installed_now = false;
    switch (a.choice) {
        case Choice::Quit:
            return false;
        case Choice::RunThis:
            return true;
        case Choice::OpenInstalled:
            break;
        case Choice::Install: {
            install::Options opt;
            opt.favourite = a.favourite;
            opt.favourite_offered = a.favourite_offered;
            opt.replace_unknown = true; // the user saw it can't be told, and chose Replace
            // Copying a few hundred MB: off the GUI thread, behind a note.
            QProgressDialog note(QStringLiteral("Installing finterm…"), QString(), 0, 0);
            note.setWindowTitle(QStringLiteral("finterm"));
            note.setCancelButton(nullptr);
            note.setMinimumDuration(0);
            note.show();
            QFutureWatcher<install::Result> watcher;
            QEventLoop loop;
            QObject::connect(&watcher, &QFutureWatcher<install::Result>::finished, &loop, &QEventLoop::quit);
            watcher.setFuture(QtConcurrent::run([env, opt] { return install::install(env, opt); }));
            if (!watcher.isFinished())
                loop.exec(QEventLoop::ExcludeUserInputEvents);
            note.close();
            const install::Result r = watcher.result();
            log_install(r);
            if (!r.ok) {
                QMessageBox::warning(
                    nullptr, QStringLiteral("finterm"),
                    QStringLiteral("finterm could not be installed: %1.\n\nThis copy runs instead.").arg(r.error));
                return true;
            }
            if (!r.warning.isEmpty())
                QMessageBox::warning(nullptr, QStringLiteral("finterm"),
                                     QStringLiteral("finterm is installed, but: %1.").arg(r.warning));
            installed_now = true;
            break;
        }
    }
    if (!install::launch_installed(st.path, profile_args())) {
        QMessageBox::warning(nullptr, QStringLiteral("finterm"),
                             QStringLiteral("finterm is installed in %1 but could not be started from there. This copy "
                                            "runs instead.")
                                 .arg(QDir::toNativeSeparators(st.path)));
        return true;
    }
    // Said on the terminal too, for whoever started it there: what was done
    // is still on the screen after this returns.
    const auto say = [](const QString& line) {
        std::printf("%s\n", line.toLocal8Bit().constData());
        std::fflush(stdout);
    };
    if (installed_now)
        say(QStringLiteral("finterm %1 is installed in %2 and has been started from there.")
                .arg(env.version, QDir::toNativeSeparators(st.path)));
    // Installed, and the installed copy started: the download is done with,
    // when the user left that ticked.
    // (This process runs from it still: moved, it stays open until this exits.)
    if (installed_now && is_download(env) && !a.trash_download) {
        say(QStringLiteral("The downloaded file stays where it is: %1").arg(QDir::toNativeSeparators(env.package)));
    } else if (installed_now && is_download(env)) {
        QString trashed;
        if (QFile::moveToTrash(env.package, &trashed)) {
            LOG_INFO("Install", "The downloaded " + env.package + " is in the Trash: " + trashed);
            say(QStringLiteral("The downloaded file %1 was moved to the Trash (it can be restored from there).")
                    .arg(QDir::toNativeSeparators(env.package)));
        } else {
            say(QStringLiteral("The downloaded file could not be moved to the Trash: %1")
                    .arg(QDir::toNativeSeparators(env.package)));
            LOG_WARN("Install", "Could not move the downloaded " + env.package + " to the Trash");
            QMessageBox::information(nullptr, QStringLiteral("finterm"),
                                     QStringLiteral("finterm is installed. The downloaded file could not be moved to "
                                                    "the Trash; delete it yourself if you like:\n%1")
                                         .arg(QDir::toNativeSeparators(env.package)));
        }
    }
    eject_disk_image_later(env.package);
    return false;
}

} // namespace finterm::setup_assistant

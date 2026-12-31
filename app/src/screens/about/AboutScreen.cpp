#include "screens/about/AboutScreen.h"

#include "app/SetupAssistant.h"
#include "core/config/BuildInfo.h"
#include "core/setup/Install.h"
#include "core/setup/WindowsInstall.h"
#include "services/updater/UpdateService.h"
#include "ui/theme/Theme.h"

#include <QApplication>
#include <QCheckBox>
#include <QDesktopServices>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QUrl>
#include <QVBoxLayout>

namespace finterm::screens {

// ── Style constants ───────────────────────────────────────────────────────────

static QString MUTED() {
    return QString("color: %1; font-size: 12px; background: transparent; "
                   "font-family: 'Consolas','Courier New',monospace;")
        .arg(ui::colors::TEXT_SECONDARY());
}

static QString PANEL() {
    return QString("background: %1; border: 1px solid %2; border-radius: 2px;")
        .arg(ui::colors::BG_SURFACE(), ui::colors::BORDER_DIM());
}

// A link: its colour says it opens a page, so it has no box. LINK_BTN is the boxed one, for actions.
static QString PLAIN_LINK() {
    return QString("QPushButton { background:transparent; border:none; color:%1; padding:8px 12px; font-size:12px;"
                   "  text-align:left; font-family:'Consolas','Courier New',monospace; }"
                   "QPushButton:hover { background:%2; text-decoration:underline; }")
        .arg(ui::colors::CYAN(), ui::colors::BG_HOVER());
}

static QString LINK_BTN() {
    return QString("QPushButton { background: %1; color: %2; border: 1px solid %3; "
                   "border-radius: 2px; padding: 8px 12px; font-size: 12px; text-align: left; "
                   "font-family: 'Consolas','Courier New',monospace; }"
                   "QPushButton:hover { background: %4; color: #38bdf8; }")
        .arg(ui::colors::BG_RAISED(), ui::colors::CYAN(), ui::colors::BORDER_ACTION(), ui::colors::BG_HOVER());
}

// ── Helpers ───────────────────────────────────────────────────────────────────

static QWidget* makePanel() {
    auto* w = new QWidget(nullptr);
    w->setStyleSheet(PANEL());
    return w;
}

static QLabel* makePanelHeader(const QString& icon, const QString& title, const QString& iconColor) {
    auto* lbl = new QLabel(QString("%1  %2").arg(icon, title));
    lbl->setStyleSheet(QString("color: %1; font-size: 11px; font-weight: bold; letter-spacing: 0.5px; "
                               "background: %2; padding: 10px 14px; border-bottom: 1px solid %3; "
                               "font-family: 'Consolas','Courier New',monospace;")
                           .arg(iconColor, ui::colors::BG_RAISED(), ui::colors::BORDER_DIM()));
    return lbl;
}

static QLabel* makeBullet(const QString& text) {
    auto* lbl = new QLabel(QString("■  %1").arg(text));
    lbl->setStyleSheet(QString("color: %1; font-size: 12px; background: transparent; "
                               "font-family: 'Consolas','Courier New',monospace;")
                           .arg(ui::colors::TEXT_SECONDARY()));
    lbl->setWordWrap(true);
    return lbl;
}

// ── Constructor ───────────────────────────────────────────────────────────────

AboutScreen::AboutScreen(QWidget* parent) : QWidget(parent) {
    setStyleSheet(QString("QWidget#AboutRoot { background: %1; }").arg(ui::colors::BG_BASE()));
    setObjectName("AboutRoot");

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // ── Scrollable content ────────────────────────────────────────────────────
    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setStyleSheet("QScrollArea { border: none; background: transparent; }");

    auto* page = new QWidget(this);
    page->setStyleSheet(QString("background: %1;").arg(ui::colors::BG_BASE()));
    auto* vl = new QVBoxLayout(page);
    vl->setContentsMargins(24, 24, 24, 24);
    vl->setSpacing(12);

    // ── Version Information ───────────────────────────────────────────────────
    {
        auto* panel = makePanel();
        auto* pvl = new QVBoxLayout(panel);
        pvl->setContentsMargins(0, 0, 0, 0);
        pvl->setSpacing(0);

        pvl->addWidget(makePanelHeader("ℹ", "VERSION INFORMATION", ui::colors::AMBER));

        auto* body = new QWidget(this);
        body->setStyleSheet("background: transparent;");
        auto* bhl = new QHBoxLayout(body);
        bhl->setContentsMargins(14, 12, 14, 12);

        auto* left = new QVBoxLayout;
        left->setSpacing(4);
        auto* name = new QLabel("finterm");
        name->setStyleSheet(QString("color: %1; font-size: 15px; font-weight: bold; background: transparent; "
                                    "font-family: 'Consolas','Courier New',monospace;")
                                .arg(ui::colors::TEXT_PRIMARY()));
        left->addWidget(name);
        auto* sub = new QLabel("NATIVE DESKTOP FINANCIAL INTELLIGENCE TERMINAL");
        sub->setStyleSheet(MUTED());
        left->addWidget(sub);
        bhl->addLayout(left);
        bhl->addStretch();

        auto* right = new QVBoxLayout;
        right->setSpacing(4);
        right->setAlignment(Qt::AlignRight);
        auto* ver = new QLabel(QStringLiteral("v%1").arg(QApplication::applicationVersion()));
        ver->setStyleSheet(QString("color: %1; font-size: 18px; font-weight: bold; background: transparent; "
                                   "font-family: 'Consolas','Courier New',monospace;")
                               .arg(ui::colors::AMBER()));
        ver->setAlignment(Qt::AlignRight);
        right->addWidget(ver);

        // Which build of the version: the download page names the same.
        auto* build = new QLabel(build_info::label().isEmpty() ? QStringLiteral("development build")
                                                               : QStringLiteral("build ") + build_info::label());
        build->setStyleSheet(MUTED());
        build->setAlignment(Qt::AlignRight);
        build->setTextInteractionFlags(Qt::TextSelectableByMouse);
        build->setToolTip(QStringLiteral("The commit this finterm was built from. A version released again "
                                         "has a newer one."));
        right->addWidget(build);

        // Check-for-updates button — user-initiated, always shows a result dialog.
        auto* check_btn = new QPushButton(QStringLiteral("Check for Updates"));
        check_btn->setStyleSheet(LINK_BTN());
        check_btn->setCursor(Qt::PointingHandCursor);
        connect(check_btn, &QPushButton::clicked, this, [this, check_btn]() {
            check_btn->setEnabled(false);
            check_btn->setText(QStringLiteral("Checking…"));
            auto& svc = services::UpdateService::instance();
            svc.set_dialog_parent(window());
            // Re-enable the button when the check completes. Using a unique
            // connection is fine since the service is a long-lived singleton.
            connect(
                &svc, &services::UpdateService::check_finished, check_btn,
                [check_btn](bool /*found*/) {
                    check_btn->setEnabled(true);
                    check_btn->setText(QStringLiteral("Check for Updates"));
                },
                Qt::SingleShotConnection);
            svc.check_for_updates(/*interactive=*/true);
        });
        right->addWidget(check_btn);

        // The automatic daily check — set by the first-time setup screen's
        // box (ticked by default), the status bar's one-time question for
        // an install set up earlier, or here. Dev builds never check.
        auto* auto_box = new QCheckBox(QStringLiteral("Auto update"));
        auto_box->setStyleSheet(MUTED());
        auto_box->setToolTip(
            QStringLiteral("Checks github.com once a day (sends only the version and platform). A new "
                           "version downloads in the background and installs when you restart or quit."));
        auto sync_auto_box = [auto_box]() {
            auto& svc = services::UpdateService::instance();
            const QSignalBlocker block(auto_box);
            auto_box->setEnabled(svc.updates_supported());
            int a = 0, b = 0, c = 0;
            if (!services::update_policy::parse_version(QApplication::applicationVersion(), a, b, c))
                auto_box->setToolTip(QStringLiteral("A development build (%1) is updated from git, not by the "
                                                    "updater — only release builds check.")
                                         .arg(QApplication::applicationVersion()));
            else if (!svc.updates_supported())
                auto_box->setToolTip(QStringLiteral("No updates are published for this platform."));
            auto_box->setChecked(svc.auto_check() == services::UpdateService::AutoCheck::On);
        };
        sync_auto_box();
        connect(&services::UpdateService::instance(), &services::UpdateService::auto_check_changed, auto_box,
                sync_auto_box);
        connect(auto_box, &QCheckBox::toggled, this,
                [](bool on) { services::UpdateService::instance().set_auto_check(on); });
        right->addWidget(auto_box, 0, Qt::AlignRight);

        // The installed copy only (on Windows: the one Settings › Apps lists,
        // whose Uninstall there does the same).
#if defined(Q_OS_WIN)
        if (install::win::installed()) {
#else
        if (install::state(install::current_env()).running_installed) {
#endif
            auto* uninstall_btn = new QPushButton(QStringLiteral("Uninstall finterm…"));
            uninstall_btn->setStyleSheet(LINK_BTN());
            uninstall_btn->setCursor(Qt::PointingHandCursor);
            uninstall_btn->setToolTip(QStringLiteral("Removes finterm, its shortcuts and its Python tools; asks "
                                                     "whether to delete your data too."));
            connect(uninstall_btn, &QPushButton::clicked, this,
                    [this]() { setup_assistant::offer_uninstall(window()); });
            right->addWidget(uninstall_btn, 0, Qt::AlignRight);
        }
        bhl->addLayout(right);

        pvl->addWidget(body);

        // Footer bar
        auto* foot = new QLabel("© 2025–2026 finterm contributors · AGPL-3.0 · Third-party attribution in NOTICE.");
        foot->setStyleSheet(QString("color: %1; font-size: 11px; background: %2; "
                                    "padding: 6px 14px; border-top: 1px solid %3; "
                                    "font-family: 'Consolas','Courier New',monospace;")
                                .arg(ui::colors::TEXT_SECONDARY(), ui::colors::BG_RAISED(), ui::colors::BORDER_DIM()));
        pvl->addWidget(foot);

        vl->addWidget(panel);
    }

    // ── License — two columns ─────────────────────────────────────────────────
    {
        auto* row = new QWidget(this);
        row->setStyleSheet("background: transparent;");
        auto* rl = new QHBoxLayout(row);
        rl->setContentsMargins(0, 0, 0, 0);
        rl->setSpacing(12);

        // Open Source
        {
            auto* panel = makePanel();
            auto* pvl = new QVBoxLayout(panel);
            pvl->setContentsMargins(0, 0, 0, 0);
            pvl->setSpacing(0);
            pvl->addWidget(makePanelHeader("📄", "OPEN SOURCE LICENSE", ui::colors::POSITIVE));

            auto* body = new QWidget(this);
            body->setStyleSheet("background: transparent;");
            auto* bvl = new QVBoxLayout(body);
            bvl->setContentsMargins(14, 10, 14, 10);
            bvl->setSpacing(6);
            bvl->addWidget(makeBullet("AGPL-3.0-or-later"));
            bvl->addWidget(makeBullet("Free for personal & educational use"));
            bvl->addWidget(makeBullet("Share modifications under same license"));
            bvl->addWidget(makeBullet("Network use counts as distribution"));
            pvl->addWidget(body);

            // Footer link
            auto* foot = new QLabel("gnu.org/licenses/agpl-3.0");
            foot->setStyleSheet(QString("color: %1; font-size: 11px; background: transparent; "
                                        "padding: 6px 14px; border-top: 1px solid %2; "
                                        "font-family: 'Consolas','Courier New',monospace;")
                                    .arg(ui::colors::CYAN(), ui::colors::BORDER_DIM()));
            pvl->addWidget(foot);

            rl->addWidget(panel, 1);
        }

        // Attribution
        {
            auto* panel = makePanel();
            auto* pvl = new QVBoxLayout(panel);
            pvl->setContentsMargins(0, 0, 0, 0);
            pvl->setSpacing(0);
            pvl->addWidget(makePanelHeader("★", "ATTRIBUTION", ui::colors::AMBER));

            auto* body = new QWidget(this);
            body->setStyleSheet("background: transparent;");
            auto* bvl = new QVBoxLayout(body);
            bvl->setContentsMargins(14, 10, 14, 10);
            bvl->setSpacing(6);
            bvl->addWidget(makeBullet("Independent project — no commercial entity"));
            bvl->addWidget(makeBullet("Third-party notices: see NOTICE"));
            bvl->addWidget(makeBullet("Patches and PRs are the path to fixes"));
            bvl->addWidget(makeBullet("AGPL-3.0 — modifications must share-alike"));
            pvl->addWidget(body);

            auto* foot = new QLabel("github.com → file an issue or PR");
            foot->setStyleSheet(QString("color: %1; font-size: 11px; background: transparent; "
                                        "padding: 6px 14px; border-top: 1px solid %2; "
                                        "font-family: 'Consolas','Courier New',monospace;")
                                    .arg(ui::colors::CYAN(), ui::colors::BORDER_DIM()));
            pvl->addWidget(foot);

            rl->addWidget(panel, 1);
        }

        vl->addWidget(row);
    }

    // ── Resources — 3×2 grid ─────────────────────────────────────────────────
    {
        auto* panel = makePanel();
        auto* pvl = new QVBoxLayout(panel);
        pvl->setContentsMargins(0, 0, 0, 0);
        pvl->setSpacing(0);
        pvl->addWidget(makePanelHeader("🌐", "RESOURCES", ui::colors::AMBER));

        auto* body = new QWidget(this);
        body->setStyleSheet("background: transparent;");
        auto* grid = new QGridLayout(body);
        grid->setContentsMargins(14, 10, 14, 12);
        grid->setSpacing(8);

        struct Link {
            QString label;
            QString url;
        };
        const Link links[] = {
            {"AGPL-3.0 License", "https://www.gnu.org/licenses/agpl-3.0.html"},
            {"Open-source Definition", "https://opensource.org/osd"},
            {"Qt Documentation", "https://doc.qt.io/qt-6/"},
        };

        for (int i = 0; i < 3; ++i) {
            auto* btn = new QPushButton(links[i].label);
            btn->setStyleSheet(PLAIN_LINK());
            btn->setFixedHeight(36);
            const QString url = links[i].url;
            connect(btn, &QPushButton::clicked, this, [url]() { QDesktopServices::openUrl(QUrl(url)); });
            grid->addWidget(btn, 0, i);
        }

        pvl->addWidget(body);
        vl->addWidget(panel);
    }

    // ── Contact ───────────────────────────────────────────────────────────────
    {
        auto* panel = makePanel();
        auto* pvl = new QVBoxLayout(panel);
        pvl->setContentsMargins(0, 0, 0, 0);
        pvl->setSpacing(0);
        pvl->addWidget(makePanelHeader("✉", "CONTACT", ui::colors::AMBER));

        auto* body =
            new QLabel("This is an open-source project. There is no commercial support, no email, and no phone. "
                       "File bug reports, feature requests, and questions on GitHub. The maintainer(s) review "
                       "issues and PRs as time permits.");
        body->setWordWrap(true);
        body->setStyleSheet(QString("color: %1; font-size: 12px; background: transparent; "
                                    "padding: 14px; "
                                    "font-family: 'Consolas','Courier New',monospace;")
                                .arg(ui::colors::TEXT_PRIMARY()));
        pvl->addWidget(body);
        vl->addWidget(panel);
    }

    vl->addStretch();
    scroll->setWidget(page);
    root->addWidget(scroll, 1);
}

} // namespace finterm::screens

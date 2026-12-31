// src/screens/setup/SetupScreen.cpp
#include "screens/setup/SetupScreen.h"

#include "core/config/AppPaths.h"
#include "core/logging/Logger.h"
#include "core/net/NetSpeedMeter.h"
#include "python/PythonSetupManager.h"
#include "screens/settings/EnginePanel.h"
#include "services/updater/UpdateService.h"
#include "ui/theme/Theme.h"
#include "ui/widgets/SpeedSparkline.h"

#include <QDateTime>
#include <QDir>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QMetaObject>
#include <QPointer>
#include <QProgressBar>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>
#include <QtConcurrent>

namespace finterm::screens {

namespace {
/// A text that wraps keeps room for `lines` of it (plus its style's own
/// margins). A layout sizes a wrapping label as if it were one line, so a
/// window shorter than the wrapped column squeezed these and cut their last
/// lines off: at the 800x600 the screen opens in, each step's note ended
/// mid-sentence and a failure's reason lost its end (seen 2026-11-30). With a
/// minimum height the layout — and so the window — cannot go below them.
void keep_lines(QLabel* label, int lines, int margins) {
    // 12 px, as these labels are styled (their font is the style sheet's, not yet the widget's).
    QFont f = label->font();
    f.setPixelSize(12);
    label->setMinimumHeight(QFontMetrics(f).lineSpacing() * lines + margins + 2);
}
} // namespace

using namespace finterm::ui;

static const QString kAccent = colors::AMBER;

// ─────────────────────────────────────────────────────────────────────────────
// Constructor
// ─────────────────────────────────────────────────────────────────────────────

SetupScreen::SetupScreen(QWidget* parent) : QWidget(parent) {
    build_ui();
    prefill_completed_steps();

    connect(&python::PythonSetupManager::instance(), &python::PythonSetupManager::progress_changed, this,
            &SetupScreen::on_progress);
    connect(&python::PythonSetupManager::instance(), &python::PythonSetupManager::setup_complete, this,
            &SetupScreen::on_setup_done);

    // 15-minute overall timeout — shows skip button if setup is stuck
    timeout_timer_ = new QTimer(this);
    timeout_timer_->setSingleShot(true);
    // Past what the screen itself says a setup takes (kSetupTimeText: 10–20
    // minutes): at 15 it called an ordinary setup "longer than expected".
    timeout_timer_->setInterval(kSlowAfterMinutes * 60 * 1000);
    connect(timeout_timer_, &QTimer::timeout, this, &SetupScreen::on_setup_timeout);

    // Liveness: system-wide network throughput meter (starts when user clicks
    // setup starts, stops on completion/skip/timeout).
    net_meter_ = new finterm::net::NetSpeedMeter(this);
    connect(net_meter_, &finterm::net::NetSpeedMeter::speed_changed, this, &SetupScreen::on_net_speed);

    // Elapsed-time ticker, drives the "Elapsed: Xm Ys" label once per second.
    elapsed_timer_ = new QTimer(this);
    elapsed_timer_->setInterval(1000);
    connect(elapsed_timer_, &QTimer::timeout, this, &SetupScreen::on_elapsed_tick);
}

// ─────────────────────────────────────────────────────────────────────────────
// Build UI
// ─────────────────────────────────────────────────────────────────────────────

void SetupScreen::build_ui() {
    setStyleSheet(QString("QWidget { background:%1; color:%2; }").arg(colors::BG_BASE(), colors::TEXT_PRIMARY()));

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    root->addStretch(2);

    auto* center = new QWidget(this);
    center->setFixedWidth(640);
    auto* cl = new QVBoxLayout(center);
    cl->setSpacing(8);

    // ── Title block ───────────────────────────────────────────────────────────
    auto* title = new QLabel("FINTERM", center);
    title->setAlignment(Qt::AlignCenter);
    title->setStyleSheet(QString("color:%1; font-family:%2; font-size:24px; font-weight:700; letter-spacing:3px;")
                             .arg(finterm::ui::colors::TEXT_PRIMARY(), fonts::DATA_FAMILY));
    cl->addWidget(title);

    subtitle_lbl_ = new QLabel("Getting your workspace ready", center);
    subtitle_lbl_->setAlignment(Qt::AlignCenter);
    subtitle_lbl_->setStyleSheet(
        QString("color:%1; font-family:%2; font-size:13px;").arg(colors::TEXT_SECONDARY(), fonts::DATA_FAMILY));
    cl->addWidget(subtitle_lbl_);

    // Brief plain-English explanation
    auto* intro = new QLabel(QStringLiteral("finterm downloads its own Python tools and data libraries once: %1 of "
                                            "disk (%2 free to start), %3, an internet connection.\nLater starts "
                                            "skip this.")
                                 .arg(QLatin1String(python::PythonSetupManager::kSetupSizeText),
                                      QLatin1String(python::PythonSetupManager::kSetupFreeText),
                                      QString::fromUtf8(python::PythonSetupManager::kSetupTimeText)),
                             center);
    intro->setAlignment(Qt::AlignCenter);
    intro->setWordWrap(true);
    intro->setStyleSheet(QString("color:%1; font-family:%2; font-size:12px; margin-top:4px; margin-bottom:12px;")
                             .arg(colors::TEXT_SECONDARY(), fonts::DATA_FAMILY));
    keep_lines(intro, 3, 16);
    cl->addWidget(intro);

    // ── Divider ───────────────────────────────────────────────────────────────
    auto* divider = new QFrame(center);
    divider->setFrameShape(QFrame::HLine);
    divider->setStyleSheet(QString("color:%1;").arg(colors::BORDER_DIM()));
    cl->addWidget(divider);
    cl->addSpacing(4);

    // ── Step rows — plain-English labels + technical key hidden inside ────────
    cl->addWidget(
        build_step_row("uv", "Download Installer", "Downloads the tool that manages everything else (~13 MB)"));
    cl->addWidget(
        build_step_row("python", "Install Python Runtime", "The programming language engine used for all analytics"));
    cl->addWidget(build_step_row("venv", "Create Isolated Workspaces",
                                 "Two sandboxed environments to keep library versions conflict-free"));
    cl->addWidget(build_step_row("packages-numpy1", "Install Trading Libraries",
                                 "Backtesting, portfolio optimization and legacy quant tools"));
    cl->addWidget(build_step_row("packages-numpy2", "Install Analytics Libraries",
                                 "Machine learning, data science and AI agent frameworks"));

    cl->addSpacing(16);

    // ── Action buttons ────────────────────────────────────────────────────────
    // Not a question: setup starts by itself once it has checked what is
    // there (prefill_completed_steps). Clickable again only to retry.
    begin_btn_ = new QPushButton("STARTING...", center);
    begin_btn_->setEnabled(false);
    begin_btn_->setFixedHeight(46);
    begin_btn_->setCursor(Qt::PointingHandCursor);
    begin_btn_->setStyleSheet(
        QString("QPushButton { background:%1; color:%2; border:none;"
                " font-family:%3; font-size:14px; font-weight:700; letter-spacing:2px; border-radius:3px; }"
                "QPushButton:hover { background:%6; }"
                "QPushButton:disabled { background:%4; color:%5; border-radius:3px; }")
            .arg(kAccent, colors::TEXT_ON_ACCENT(), fonts::DATA_FAMILY, colors::BG_RAISED(), colors::TEXT_DIM())
            .arg(finterm::ui::colors::AMBER_HOVER()));
    connect(begin_btn_, &QPushButton::clicked, this, &SetupScreen::on_begin_setup);
    cl->addWidget(begin_btn_);

    // Status label
    status_label_ = new QLabel({}, center);
    status_label_->setAlignment(Qt::AlignCenter);
    status_label_->setWordWrap(true);
    status_label_->setStyleSheet(QString("color:%1; font-family:%2; font-size:12px; margin-top:6px;")
                                     .arg(colors::TEXT_SECONDARY(), fonts::DATA_FAMILY));
    keep_lines(status_label_, 3, 6); // (what says why a setup stopped)
    cl->addWidget(status_label_);

    // ── Liveness row: elapsed time + ↓/↑ network speed + sparkline ───────────
    // Hidden until setup starts so it doesn't clutter the idle view.
    live_row_ = new QWidget(center);
    live_row_->setVisible(false);
    auto* live_hl = new QHBoxLayout(live_row_);
    live_hl->setContentsMargins(0, 4, 0, 0);
    live_hl->setSpacing(12);

    const QString stat_css =
        QString("color:%1; font-family:%2; font-size:12px;").arg(colors::TEXT_SECONDARY(), fonts::DATA_FAMILY);
    elapsed_lbl_ = new QLabel("Elapsed: 0s", live_row_);
    elapsed_lbl_->setStyleSheet(stat_css);
    elapsed_lbl_->setFixedWidth(120);
    live_hl->addWidget(elapsed_lbl_);

    down_lbl_ = new QLabel("\u2193 0 B/s", live_row_);
    down_lbl_->setStyleSheet(stat_css);
    down_lbl_->setFixedWidth(110);
    live_hl->addWidget(down_lbl_);

    up_lbl_ = new QLabel("\u2191 0 B/s", live_row_);
    up_lbl_->setStyleSheet(stat_css);
    up_lbl_->setFixedWidth(110);
    live_hl->addWidget(up_lbl_);

    sparkline_ = new finterm::ui::SpeedSparkline(live_row_);
    sparkline_->setMinimumHeight(18);
    sparkline_->set_line_color(QColor(kAccent));
    QColor accent_fill(kAccent);
    accent_fill.setAlpha(48);
    sparkline_->set_fill_color(accent_fill);
    live_hl->addWidget(sparkline_, 1);

    cl->addWidget(live_row_);

    summary_lbl_ = new QLabel({}, center);
    summary_lbl_->setAlignment(Qt::AlignCenter);
    summary_lbl_->setWordWrap(true);
    summary_lbl_->setStyleSheet(
        QString("color:%1; font-family:%2; font-size:12px;").arg(colors::TEXT_SECONDARY(), fonts::DATA_FAMILY));
    cl->addWidget(summary_lbl_);

    // Skip button
    skip_btn_ = new QPushButton("SKIP && CONTINUE", center);
    skip_btn_->setFixedHeight(36);
    skip_btn_->setCursor(Qt::PointingHandCursor);
    skip_btn_->setVisible(false);
    skip_btn_->setStyleSheet(
        QString("QPushButton { background:%5; border:1px solid %6; color:%2; "
                " font-family:%1; font-size:12px; font-weight:600; letter-spacing:1px; border-radius:3px; }"
                "QPushButton:hover { background:%3; border-color:%4; }")
            .arg(fonts::DATA_FAMILY).arg(colors::TEXT_ACTION()).arg(finterm::ui::colors::BG_ACTION_HOVER()).arg(finterm::ui::colors::TEXT_SECONDARY())
            .arg(finterm::ui::colors::BG_ACTION()).arg(finterm::ui::colors::BORDER_ACTION()));
    connect(skip_btn_, &QPushButton::clicked, this, &SetupScreen::on_skip_clicked);
    cl->addWidget(skip_btn_);

    // Updates: one box, ticked — the one thing asked here, because it is the
    // same on every system (the Windows wizard and the Linux / macOS install
    // offer need no box of their own). Only where this build can update
    // itself, and only while the user has not answered: taken as the answer
    // when setup hands over to the app (keep_update_choice), so the status
    // bar does not ask again — but only when the screen was there long enough
    // to be read (kReadSeconds). Unticked, finterm contacts nobody for updates.
    if (auto& updates = services::UpdateService::instance();
        updates.updates_supported() && updates.auto_check() == services::UpdateService::AutoCheck::Unasked) {
        auto_update_ = new QCheckBox("Update automatically", center);
        auto_update_->setChecked(true);
        // What "automatically" comes to depends on whether this copy can replace itself.
        auto_update_->setToolTip(
            updates.can_update_in_place()
                ? "finterm then asks GitHub once a day whether there is a newer version, downloads it, and puts it "
                  "in when you restart. Change it any time in About."
                : "finterm then asks GitHub once a day whether there is a newer version and shows it in the status "
                  "bar; its installer puts it in when you choose. Change it any time in About.");
        // Not by a key pressed while setup runs: the box is the only control
        // in use for most of it, and its tick would go unnoticed.
        auto_update_->setFocusPolicy(Qt::NoFocus);
        shown_.start();
        auto_update_->setStyleSheet(
            QString("QCheckBox { color:%1; font-family:%2; font-size:12px; margin-top:6px; spacing:8px; }"
                    "QCheckBox::indicator { width:13px; height:13px; border:1px solid %3; border-radius:2px;"
                    " background:%4; }"
                    "QCheckBox::indicator:checked { background:%5; border-color:%5; }")
                .arg(colors::TEXT_SECONDARY(), fonts::DATA_FAMILY, colors::BORDER_MED(), colors::BG_RAISED(),
                     colors::POSITIVE()));
        cl->addWidget(auto_update_);
    }

    // Local AI is installed by itself, or already here: said, not asked — there
    // is no user yet whose answer could be kept (the question about the
    // engine comes once, in the status bar, after sign-in).
    auto* engine_title = new QLabel("Local AI (optional)", center);
    engine_title->setStyleSheet(QString("color:%1; font-family:%2; font-size:12px; font-weight:600; margin-top:8px;")
                                    .arg(colors::TEXT_SECONDARY(), fonts::DATA_FAMILY));
    cl->addWidget(engine_title);
    cl->addWidget(new EnginePanel(EnginePanel::Mode::LookOnly, center));

    // Install dir — small, dim, for power users
    auto* dir_label = new QLabel("Installing to: " + python::PythonSetupManager::instance().install_dir(), center);
    dir_label->setAlignment(Qt::AlignCenter);
    dir_label->setStyleSheet(QString("color:%1; font-family:%2; font-size:12px; margin-top:6px;")
                                 .arg(colors::TEXT_SECONDARY(), fonts::DATA_FAMILY));
    cl->addWidget(dir_label);

    auto* hcenter = new QHBoxLayout();
    hcenter->addStretch();
    hcenter->addWidget(center);
    hcenter->addStretch();

    root->addLayout(hcenter);
    root->addStretch(3);

}

QWidget* SetupScreen::build_step_row(const QString& key, const QString& label, const QString& sublabel) {
    auto* row = new QWidget(this);
    auto* hl = new QHBoxLayout(row);
    hl->setContentsMargins(0, 6, 0, 6);
    hl->setSpacing(12);

    // Left: label stack (name + description)
    auto* label_col = new QWidget(row);
    label_col->setFixedWidth(300); // each step's note in two lines (at 220 they took three, and the third was cut)
    auto* label_vl = new QVBoxLayout(label_col);
    label_vl->setContentsMargins(0, 0, 0, 0);
    label_vl->setSpacing(2);

    auto* lbl = new QLabel(label, label_col);
    lbl->setStyleSheet(QString("color:%1; font-family:%2; font-size:12px; font-weight:600;")
                           .arg(colors::TEXT_SECONDARY(), fonts::DATA_FAMILY));
    label_vl->addWidget(lbl);

    auto* sub = new QLabel(sublabel, label_col);
    sub->setWordWrap(true);
    sub->setStyleSheet(
        QString("color:%1; font-family:%2; font-size:12px;").arg(colors::TEXT_SECONDARY(), fonts::DATA_FAMILY));
    keep_lines(sub, 2, 0);
    label_vl->addWidget(sub);

    hl->addWidget(label_col);

    // Middle: progress bar
    auto* bar = new QProgressBar(row);
    bar->setRange(0, 100);
    bar->setValue(0);
    bar->setTextVisible(false);
    bar->setFixedHeight(10);
    bar->setStyleSheet(QString("QProgressBar { background:%1; border:1px solid %2; border-radius:5px; }"
                               "QProgressBar::chunk { background:%3; border-radius:5px; }")
                           .arg(colors::BG_RAISED(), colors::BORDER_DIM(), kAccent));
    hl->addWidget(bar, 1);

    // Right: status badge
    auto* status = new QLabel("Waiting", row);
    status->setFixedWidth(72);
    status->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    status->setStyleSheet(
        QString("color:%1; font-family:%2; font-size:12px;").arg(colors::TEXT_SECONDARY(), fonts::DATA_FAMILY));
    hl->addWidget(status);

    StepUI step;
    step.label = lbl;
    step.sublabel = sub;
    step.bar = bar;
    step.status = status;
    steps_[key] = step;

    return row;
}

// ─────────────────────────────────────────────────────────────────────────────
// Actions
// ─────────────────────────────────────────────────────────────────────────────

// ─────────────────────────────────────────────────────────────────────────────
// Pulse helpers
// ─────────────────────────────────────────────────────────────────────────────

// A step that is running and has no figure to show: the bar moves without
// claiming one (Qt's busy state). It used to be driven by a timer — up to 85
// in eight seconds, whatever the step was doing — and the long package
// install sat at "5%" for its ten to twenty minutes (seen 2026-11-30).
void SetupScreen::set_busy(const QString& key, bool busy) {
    if (!steps_.contains(key))
        return;
    auto* bar = steps_[key].bar;
    if (busy) {
        bar->setRange(0, 0);
    } else if (bar->maximum() == 0) {
        bar->setRange(0, 100);
        bar->setValue(0);
    }
}

void SetupScreen::mark_step_active(const QString& key) {
    if (!steps_.contains(key))
        return;
    auto& s = steps_[key];
    s.status->setText("Working...");
    s.status->setStyleSheet(QString("color:%1; font-family:%2; font-size:12px;").arg(kAccent, fonts::DATA_FAMILY));
    set_busy(key, true);
}

// ─────────────────────────────────────────────────────────────────────────────
// Actions
// ─────────────────────────────────────────────────────────────────────────────

void SetupScreen::on_begin_setup() {
    begin_btn_->setEnabled(false);
    begin_btn_->setText("SETTING UP...");
    status_label_->setText("Setup in progress — please keep the application open");
    status_label_->setStyleSheet(
        QString("color:%1; font-family:%2; font-size:12px; margin-top:6px;").arg(kAccent, fonts::DATA_FAMILY));

    // Show liveness row and start throughput + elapsed meters.
    setup_started_ms_ = QDateTime::currentMSecsSinceEpoch();
    if (live_row_)
        live_row_->setVisible(true);
    if (elapsed_lbl_)
        elapsed_lbl_->setText("Elapsed: 0s");
    if (down_lbl_)
        down_lbl_->setText(QStringLiteral("\u2193 0 B/s"));
    if (up_lbl_)
        up_lbl_->setText(QStringLiteral("\u2191 0 B/s"));
    if (net_meter_)
        net_meter_->start(1000);
    if (elapsed_timer_)
        elapsed_timer_->start();

    if (timeout_timer_)
        timeout_timer_->start();
    if (!python::PythonSetupManager::instance().is_running())
        python::PythonSetupManager::instance().run_setup();
}

void SetupScreen::on_net_speed(qint64 down_bps, qint64 up_bps) {
    if (down_lbl_)
        down_lbl_->setText(QStringLiteral("\u2193 ") + finterm::net::NetSpeedMeter::format_bps(down_bps));
    if (up_lbl_)
        up_lbl_->setText(QStringLiteral("\u2191 ") + finterm::net::NetSpeedMeter::format_bps(up_bps));
    if (sparkline_)
        sparkline_->push(down_bps);
}

void SetupScreen::on_elapsed_tick() {
    if (!elapsed_lbl_ || setup_started_ms_ == 0)
        return;
    const qint64 secs = (QDateTime::currentMSecsSinceEpoch() - setup_started_ms_) / 1000;
    QString text;
    if (secs < 60)
        text = QString("Elapsed: %1s").arg(secs);
    else
        text = QString("Elapsed: %1m %2s").arg(secs / 60).arg(secs % 60);
    elapsed_lbl_->setText(text);
}

void SetupScreen::on_progress(const python::SetupProgress& progress) {
    const QString& key = progress.step;

    if (steps_.contains(key)) {
        auto& s = steps_[key];

        if (progress.is_error) {
            set_busy(key, false);
            s.status->setText("FAILED");
            s.status->setStyleSheet(
                QString("color:%1; font-family:%2; font-size:12px;").arg(colors::RED(), fonts::DATA_FAMILY));
        } else if (progress.progress == 0) {
            // The step started, or is at work with no figure of its own.
            mark_step_active(key);
        } else if (progress.progress >= 100) {
            mark_step_done(key);
            if (progress.partial) {
                s.status->setText("PARTIAL");
                s.status->setStyleSheet(
                    QString("color:%1; font-family:%2; font-size:12px;").arg(colors::WARNING(), fonts::DATA_FAMILY));
            }
        } else {
            // A real figure: a stage reached, or packages done of those to do.
            set_busy(key, false);
            s.bar->setValue(progress.progress);
            s.status->setText(QString("%1%").arg(progress.progress));
            s.status->setStyleSheet(
                QString("color:%1; font-family:%2; font-size:12px;").arg(kAccent, fonts::DATA_FAMILY));
        }
    }

    // Plain-English status line — strip internal technical messages
    QString msg = progress.message;
    // Replace internal step identifiers users don't need to see
    msg.replace("venv-numpy1", "Trading workspace");
    msg.replace("venv-numpy2", "Analytics workspace");
    msg.replace("requirements-numpy1.txt", "trading library list");
    msg.replace("requirements-numpy2.txt", "analytics library list");
    status_label_->setText(msg);
}

void SetupScreen::on_setup_done(bool success, const QString& error) {
    // Stop liveness meters regardless of outcome.
    if (net_meter_)
        net_meter_->stop();
    if (elapsed_timer_)
        elapsed_timer_->stop();

    if (success) {
        const QStringList missing = python::PythonSetupManager::instance().failed_packages();
        LOG_INFO("SetupScreen", missing.isEmpty() ? QStringLiteral("Python setup completed — all steps done")
                                                  : "Python setup completed without " + missing.join(", "));
        QString names = missing.mid(0, 3).join(", ");
        if (missing.size() > 3)
            names += QString(" and %1 more").arg(missing.size() - 3);
        status_label_->setText(missing.isEmpty()
                                   ? QStringLiteral("Everything is ready! Launching finterm...")
                                   : QString("Could not install %1 — finterm will try again at the next start. "
                                             "Launching...")
                                         .arg(names));
        status_label_->setStyleSheet(
            QString("color:%1; font-family:%2; font-size:12px; margin-top:6px;")
                .arg(missing.isEmpty() ? colors::GREEN() : colors::WARNING(), fonts::DATA_FAMILY));
        begin_btn_->setText("LAUNCHING...");
        if (timeout_timer_)
            timeout_timer_->stop();
        QTimer::singleShot(missing.isEmpty() ? 1500 : 6000, this, [this]() {
            keep_update_choice();
            emit setup_complete();
        });
    } else {
        for (auto it = steps_.keyBegin(); it != steps_.keyEnd(); ++it)
            set_busy(*it, false);
        // (No "taking longer than expected" over a setup that has stopped.)
        if (timeout_timer_)
            timeout_timer_->stop();

        begin_btn_->setEnabled(true);
        begin_btn_->setText("RETRY SETUP");
        // What stopped it, in its own words (its first line), and what to do:
        // a download needs the network; anything else, a look at the log.
        const QString why = error.section(QLatin1Char('\n'), 0, 0).trimmed();
        const bool network = why.contains(QLatin1String("download"), Qt::CaseInsensitive) ||
                             why.startsWith(QLatin1String("Python installation"));
        // (The packages: most often the network, sometimes the disk — its reason is in `why`.)
        const bool packages = why.startsWith(QLatin1String("Package installation"));
        status_label_->setText(why.startsWith(QLatin1String("Not enough disk space")) ? why
                               : packages ? QStringLiteral("Setup stopped: %1. Check your internet connection and "
                                                           "disk space, then retry.")
                                                .arg(why.left(170)) // (two lines of the label; the log has all of it)
                               : network ? QStringLiteral("Setup stopped: %1. Check your internet connection and try again.")
                                               .arg(why)
                                         : QStringLiteral("Setup stopped: %1. Try again; if it stops again, the log in "
                                                          "%2 says more.")
                                               .arg(why.isEmpty() ? QStringLiteral("no reason given") : why,
                                                    QDir::toNativeSeparators(AppPaths::logs())));
        status_label_->setStyleSheet(QString("color:%1; font-family:%2; font-size:12px; margin-top:6px;")
                                         .arg(colors::RED(), fonts::DATA_FAMILY));
        LOG_ERROR("SetupScreen", "Setup failed: " + error);
    }
}

void SetupScreen::on_skip_clicked() {
    LOG_INFO("SetupScreen", "User skipped setup — launching app");
    if (timeout_timer_)
        timeout_timer_->stop();
    if (net_meter_)
        net_meter_->stop();
    if (elapsed_timer_)
        elapsed_timer_->stop();
    for (auto it = steps_.keyBegin(); it != steps_.keyEnd(); ++it)
        set_busy(*it, false);
    keep_update_choice();
    emit setup_complete();
}

void SetupScreen::keep_update_choice() {
    auto& updates = services::UpdateService::instance();
    // A box nobody had time to read is no answer: an install that is already
    // set up can be sent here by a slow start-up check, and is through in a
    // second or two — the status bar then asks, as before. (And an answer
    // given elsewhere meanwhile stands.)
    constexpr int kReadSeconds = 20;
    if (auto_update_ && shown_.isValid() && shown_.elapsed() >= kReadSeconds * 1000 &&
        updates.auto_check() == services::UpdateService::AutoCheck::Unasked)
        updates.set_auto_check(auto_update_->isChecked());
}

void SetupScreen::on_setup_timeout() {
    LOG_WARN("SetupScreen", QString("Setup still running after %1 minutes — showing the skip option").arg(kSlowAfterMinutes));
    status_label_->setText("Setup is taking longer than expected — possibly a slow internet connection.\n"
                           "You can wait or skip and continue with limited functionality.");
    status_label_->setStyleSheet(QString("color:%1; font-family:%2; font-size:12px; margin-top:6px;")
                                     .arg(colors::TEXT_SECONDARY(), fonts::DATA_FAMILY));
    if (skip_btn_)
        skip_btn_->setVisible(true);
}

void SetupScreen::mark_step_done(const QString& key) {
    if (!steps_.contains(key))
        return;
    auto& s = steps_[key];
    s.bar->setRange(0, 100);
    s.bar->setValue(100);
    s.status->setText("DONE");
    s.status->setStyleSheet(
        QString("color:%1; font-family:%2; font-size:12px;").arg(colors::GREEN(), fonts::DATA_FAMILY));
}

void SetupScreen::prefill_completed_steps() {
    // check_status() slow path can spawn Python processes (up to ~15s on first run).
    // Run it on a background thread and post results back to the UI thread — P1/P8.
    QPointer<SetupScreen> self = this;
    (void)QtConcurrent::run([self]() {
        const auto status = python::PythonSetupManager::instance().check_status();
        QMetaObject::invokeMethod(
            self,
            [self, status]() {
                if (!self)
                    return;

                if (status.uv_installed)
                    self->mark_step_done("uv");
                if (status.python_installed)
                    self->mark_step_done("python");
                // "venv" step = both venv directories created (python exe present)
                if (status.venv_numpy1_created && status.venv_numpy2_created)
                    self->mark_step_done("venv");
                // package steps = packages actually installed (marker file present)
                if (status.venv_numpy1_ready)
                    self->mark_step_done("packages-numpy1");
                if (status.venv_numpy2_ready)
                    self->mark_step_done("packages-numpy2");

                const bool any_done = status.uv_installed || status.python_installed || status.venv_numpy1_created ||
                                      status.venv_numpy2_created || status.venv_numpy1_ready ||
                                      status.venv_numpy2_ready;

                self->summary_lbl_->setText({});

                // Nothing to decide: the setup starts by itself (the button
                // comes back as RETRY SETUP if it stops). Also when this check
                // finds all of it in place — the one at start, which sent us
                // here, can differ (its Python probe has 5 s: a cold disk, a
                // scanner). The run then finds nothing to do, records that,
                // and opens finterm. Stopping here instead ("ALREADY
                // COMPLETE", a disabled button) left no way on but to quit.
                self->subtitle_lbl_->setText(any_done ? "Finishing your workspace setup"
                                                      : "Getting your workspace ready");
                self->on_begin_setup();
            },
            Qt::QueuedConnection);
    });
}

} // namespace finterm::screens

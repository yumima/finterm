#include "ui/widgets/PythonSetupIndicator.h"

#include "python/PythonSetupManager.h"
#include "ui/theme/Theme.h"
#include "ui/theme/ThemeManager.h"

#include <QHBoxLayout>
#include <QLabel>

namespace finterm::ui {

using python::PythonSetupManager;

namespace {
const QString kTip = QStringLiteral("finterm is installing the Python packages this version needs, in the "
                                    "background.\nUntil it finishes, what they provide may not work yet — the "
                                    "TV's YouTube streams (yt-dlp), some analytics.");
}

PythonSetupIndicator::PythonSetupIndicator(QWidget* parent) : QWidget(parent) {
    setObjectName("sbPySetup");
    auto* hl = new QHBoxLayout(this);
    hl->setContentsMargins(0, 0, 0, 0);
    hl->setSpacing(0);
    label_ = new QLabel(QStringLiteral("INSTALLING PYTHON PACKAGES…"));
    label_->setObjectName("sbPySetupLabel");
    label_->setToolTip(kTip);
    auto* sep = new QLabel(QStringLiteral("  |  "));
    sep->setObjectName("sbPySetupSep");
    hl->addWidget(label_);
    hl->addWidget(sep);

    auto& mgr = PythonSetupManager::instance();
    // A bar made after run_setup() started (a second window) shows it too.
    setVisible(mgr.is_running());
    connect(&mgr, &PythonSetupManager::progress_changed, this, [this](const python::SetupProgress& p) {
        if (p.step == QLatin1String("complete"))
            return;
        label_->setToolTip(kTip + QStringLiteral("\n\nNow: ") + p.message);
        show();
    });
    // Connected after the manager's own handler, so is_running() already
    // counts this run as done: a second run still going keeps it shown.
    connect(&mgr, &PythonSetupManager::setup_complete, this,
            [this](bool, const QString&) { setVisible(PythonSetupManager::instance().is_running()); });

    connect(&ThemeManager::instance(), &ThemeManager::theme_changed, this,
            [this](const ThemeTokens&) { refresh_theme(); });
    refresh_theme();
}

void PythonSetupIndicator::refresh_theme() {
    setStyleSheet(QString("#sbPySetupLabel { color:%1; background:transparent; font-size:11px; font-weight:bold; }"
                          "#sbPySetupSep { color:%2; background:transparent; }")
                      .arg(colors::AMBER())
                      .arg(colors::BORDER_DIM()));
}

} // namespace finterm::ui

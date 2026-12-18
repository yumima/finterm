// src/ui/widgets/RequirementsLive.cpp — the live RequirementEnvironment and
// open_setup_link() (see Requirements.h). Kept apart from Requirements.cpp so
// the pure check links into unit tests without the app's singletons.

#include "core/events/EventBus.h"
#include "python/PythonSetupManager.h"
#include "ui/widgets/Requirements.h"

#include <QFileInfo>
#include <QVariantMap>

namespace finterm::ui {

namespace {

class LiveRequirementEnvironment final : public RequirementEnvironment {
  public:
    // Both venvs exist (a script runs in one or the other by its path, PythonRunner). Existence
    // only: a run in a venv whose packages are out of date still starts and reports its own error.
    bool python_ready() const override {
        const auto& m = python::PythonSetupManager::instance();
        return QFileInfo::exists(m.python_path(QStringLiteral("venv-numpy1"))) &&
               QFileInfo::exists(m.python_path(QStringLiteral("venv-numpy2")));
    }

    bool python_setup_running() const override { return python::PythonSetupManager::instance().is_running(); }
};

} // namespace

const RequirementEnvironment& live_requirement_environment() {
    static const LiveRequirementEnvironment env;
    return env;
}

RequirementStatus check_requirements(const QList<Requirement>& requirements) {
    return check_requirements(requirements, live_requirement_environment());
}

void watch_requirement_changes(QObject* context, std::function<void()> on_change) {
    if (!context || !on_change)
        return;
    QObject::connect(
        &python::PythonSetupManager::instance(), &python::PythonSetupManager::setup_complete, context,
        [on_change](bool, const QString&) { on_change(); }, Qt::QueuedConnection);
}

void open_setup_link(const SetupLink& link, QWidget*) {
    if (!link.valid())
        return;
    QVariantMap nav{{QStringLiteral("screen_id"), link.screen_id}};
    if (!link.section.isEmpty())
        nav.insert(QStringLiteral("section"), link.section);
    if (!link.focus.isEmpty())
        nav.insert(QStringLiteral("focus"), link.focus);
    EventBus::instance().publish(QStringLiteral("nav.switch_screen"), nav);
}

} // namespace finterm::ui

// src/ui/widgets/Requirements.cpp — the pure part of Requirements.h (QtCore
// only, so unit tests link it alone). The live environment and
// open_setup_link() are in RequirementsLive.cpp.

#include "ui/widgets/Requirements.h"

#include <QCoreApplication>

#include <utility>

namespace finterm::ui {

namespace {

QString req_tr(const char* text) {
    return QCoreApplication::translate("Requirements", text);
}

} // namespace

Requirement Requirement::with_action(const QString& text, std::function<void()> fn) const {
    Requirement r = *this;
    const bool usable = !text.isEmpty() && static_cast<bool>(fn);
    r.action_text = usable ? text : QString();
    r.action = usable ? std::move(fn) : std::function<void()>();
    return r;
}

Requirement Requirement::python() {
    Requirement r;
    r.kind = RequirementKind::PythonReady;
    return r;
}

bool has_host_action(const RequirementStatus& status) {
    return !status.ok && !status.retry && !status.pending && static_cast<bool>(status.missing.action) &&
           !status.missing.action_text.isEmpty() && status.action_text == status.missing.action_text &&
           !status.link.valid();
}

RequirementStatus apply_host_action(RequirementStatus status) {
    if (status.ok || status.retry || status.pending || !status.missing.action || status.missing.action_text.isEmpty() ||
        has_host_action(status))
        return status;
    // The standard fix (open Settings) stays reachable as the second button.
    if (status.secondary_text.isEmpty() && !status.action_text.isEmpty() && status.link.valid()) {
        status.secondary_text = status.action_text;
        status.secondary_link = status.link;
    }
    status.action_text = status.missing.action_text;
    status.link = SetupLink{};
    return status;
}

RequirementStatus check_requirements(const QList<Requirement>& requirements, const RequirementEnvironment& env) {
    for (const Requirement& r : requirements) {
        RequirementStatus st;
        st.missing = r;
        switch (r.kind) {
            case RequirementKind::PythonReady:
                if (env.python_ready())
                    continue;
                if (env.python_setup_running()) {
                    st.title = req_tr("Setting up Python…");
                    st.message = req_tr("The analytics environment is being installed; this view loads as soon as "
                                        "it is ready.");
                    st.pending = true;
                    break;
                }
                st.title = req_tr("Python is not set up yet");
                st.message = req_tr("The analytics environment is missing or out of date. Settings shows the Python "
                                    "setup and can run it again.");
                st.action_text = req_tr("OPEN SETTINGS");
                st.link = SetupLink{QStringLiteral("settings"), {}, {}};
                break;
        }
        st.ok = false;
        return apply_host_action(st);
    }
    return RequirementStatus{};
}

} // namespace finterm::ui

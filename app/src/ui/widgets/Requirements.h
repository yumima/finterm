#pragma once
// Requirements — what a view needs before its action can run (today: the
// Python environment), a pure check of a list of them, and where the user
// fixes what is missing.
//
//   const ui::RequirementStatus st = ui::check_requirements({ui::Requirement::python()}); // live terminal
//   if (!st.ok) { empty_state->apply(ui::EmptyState::needs_setup_spec(st)); ... ui::open_setup_link(st.link); }
//
// ui::AutoLoadPane::set_requirements() does exactly this on every show and
// shows the "needs setup" page with a button that opens Settings. The check
// itself is pure over a RequirementEnvironment, so tests pass a fake one;
// live_requirement_environment() asks PythonSetupManager.

#include <QList>
#include <QString>

#include <functional>

class QObject;
class QWidget;

namespace finterm::ui {

enum class RequirementKind { PythonReady };

struct Requirement {
    RequirementKind kind = RequirementKind::PythonReady;
    /// Optional host fix that is not a Settings deep link: when this requirement is
    /// the one missing, the "needs setup" page's PRIMARY button says `action_text`
    /// and runs `action`; the standard link moves to the secondary button. Never
    /// used while the check itself could not be made (RequirementStatus::retry keeps RETRY).
    QString action_text;
    std::function<void()> action;

    /// A copy with the host fix above (`text` empty or `fn` empty = none).
    Requirement with_action(const QString& text, std::function<void()> fn) const;

    static Requirement python();
};

/// Where the user fixes a missing requirement.
struct SetupLink {
    QString screen_id; ///< the screen to open ("settings"), or empty
    QString section;   ///< a section of that screen, when it takes one
    QString focus;     ///< optional item inside the section
    bool valid() const { return !screen_id.isEmpty(); }
};

struct RequirementStatus {
    bool ok = true;
    Requirement missing;  ///< the first unmet requirement (when !ok)
    QString title;        ///< "Python is not set up yet"
    QString message;      ///< names exactly what is missing and where to fix it
    QString action_text;  ///< "OPEN SETTINGS" (empty when there is nothing to open)
    SetupLink link;
    /// The check itself could not be made: the requirement may well be met. The
    /// action ("RETRY") re-checks instead of opening `link`.
    bool retry = false;
    /// Optional second action on the needs-setup page ("" = none) and where it goes.
    QString secondary_text;
    SetupLink secondary_link;
    /// Not decided yet: the requirement may well be met in a moment (Python setup
    /// is installing). `title` says what is awaited; there is no action and no
    /// link. Show a neutral waiting state, never the setup page, run nothing, and
    /// check again when it settles (watch_requirement_changes). ok is false while pending.
    bool pending = false;
};

/// What the checks may ask about the terminal. Fake it in tests.
class RequirementEnvironment {
  public:
    virtual ~RequirementEnvironment() = default;
    virtual bool python_ready() const = 0;
    /// Python setup is running: not ready may become ready in a moment.
    virtual bool python_setup_running() const { return false; }
};

/// The live terminal. GUI thread.
const RequirementEnvironment& live_requirement_environment();

/// Calls `on_change` — queued, on `context`'s thread, for as long as `context`
/// lives — whenever something a requirement depends on changes: today Python
/// setup finishing (PythonSetupManager::setup_complete). Re-check idempotently.
/// Live terminal, GUI thread (RequirementsLive.cpp: not linked into the pure unit tests).
void watch_requirement_changes(QObject* context, std::function<void()> on_change);

/// The first unmet requirement in list order (ok when all are met). Pure given `env`.
/// A missing requirement that carries a host fix (Requirement::with_action) comes
/// back with it applied (apply_host_action).
RequirementStatus check_requirements(const QList<Requirement>& requirements, const RequirementEnvironment& env);
/// `status` with status.missing's host fix as the primary action: action_text =
/// missing.action_text, link cleared (the caller runs missing.action), and the
/// standard action moved to the secondary button when that is free. Unchanged when
/// ok, retry, no fix, or already applied. For custom checks that set missing.action.
RequirementStatus apply_host_action(RequirementStatus status);
/// True when `status`'s primary button is the missing requirement's host fix.
bool has_host_action(const RequirementStatus& status);
/// Same, against the live terminal.
RequirementStatus check_requirements(const QList<Requirement>& requirements);

/// Opens where `link` points (nav.switch_screen {"screen_id", "section", "focus"}).
/// `context` is unused today (kept for a dialog parent).
void open_setup_link(const SetupLink& link, QWidget* context = nullptr);

} // namespace finterm::ui

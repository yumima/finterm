#pragma once

#include <QJsonObject>
#include <QMap>
#include <QMessageBox>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>

#include <functional>

namespace finterm::workflow {

/// Confirmation types that require user approval.
enum class ConfirmationType {
    Trade,
    WorkflowStart,
};

/// Risk level for confirmation dialogs.
enum class RiskLevel { Low, Medium, High, Critical };

/// Confirmation request data.
struct ConfirmationRequest {
    QString id;
    ConfirmationType type;
    RiskLevel risk = RiskLevel::Low;
    QString title;
    QString message;
    QJsonObject details;
    bool paper_trading = true;
};

/// Asks the user before a workflow does something with real consequences (a live order).
/// Paper actions below Critical are approved without asking.
///
/// The question is a dialog this service opens itself (window-modal, default No), so an
/// answer never depends on some screen being open to listen. Until the user answers, the
/// asking node stays in flight; nothing is approved by timing out.
class ConfirmationService : public QObject {
    Q_OBJECT
  public:
    static ConfirmationService& instance();

    /// Ask; `callback(approved, notes)` runs once, on this (the GUI) thread.
    void request(const ConfirmationRequest& req, std::function<void(bool approved, const QString& notes)> callback);

    /// Answer a pending question (the dialog does this; tests call it directly).
    void resolve(const QString& id, bool approved, const QString& notes = {});

    /// Deny every pending question and close its dialog: a stopped workflow must not act on
    /// a "Yes" given after the stop.
    void reject_all(const QString& reason);

    /// Ids of the questions still waiting for an answer.
    QStringList pending_ids() const { return pending_.keys(); }

  private:
    ConfirmationService();
    void show_dialog(const ConfirmationRequest& req);

    struct PendingConfirmation {
        ConfirmationRequest request;
        std::function<void(bool, const QString&)> callback;
        QPointer<QMessageBox> dialog;
    };
    QMap<QString, PendingConfirmation> pending_;
};

} // namespace finterm::workflow

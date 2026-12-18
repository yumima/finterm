#include "services/workflow/ConfirmationService.h"

#include "core/logging/Logger.h"
#include "services/workflow/AuditLogger.h"

#include <QApplication>
#include <QUuid>

namespace finterm::workflow {

ConfirmationService& ConfirmationService::instance() {
    static ConfirmationService s;
    return s;
}

ConfirmationService::ConfirmationService() : QObject(nullptr) {}

void ConfirmationService::request(const ConfirmationRequest& req, std::function<void(bool, const QString&)> callback) {
    // Auto-approve paper trading for non-critical actions
    if (req.paper_trading && req.risk != RiskLevel::Critical) {
        LOG_INFO("Confirmation", QString("Auto-approved (paper): %1").arg(req.title));
        AuditLogger::instance().log(AuditAction::ConfirmationApproved, {}, {}, {}, "Auto-approved (paper trading)",
                                    req.details, true);
        callback(true, "Auto-approved (paper trading)");
        return;
    }

    // Store pending and emit signal for UI
    QString id = req.id.isEmpty() ? QUuid::createUuid().toString(QUuid::WithoutBraces) : req.id;
    ConfirmationRequest mutable_req = req;
    mutable_req.id = id;

    pending_.insert(id, {mutable_req, std::move(callback), {}});
    show_dialog(mutable_req);

    LOG_INFO("Confirmation", QString("Requesting: %1 (risk=%2)")
                                 .arg(req.title)
                                 .arg(req.risk == RiskLevel::Critical ? "CRITICAL"
                                      : req.risk == RiskLevel::High   ? "HIGH"
                                      : req.risk == RiskLevel::Medium ? "MEDIUM"
                                                                      : "LOW"));
}

void ConfirmationService::show_dialog(const ConfirmationRequest& req) {
    QWidget* parent = QApplication::activeWindow();
    auto* box = new QMessageBox(QMessageBox::Warning, req.title, req.message, QMessageBox::Yes | QMessageBox::No,
                                parent);
    box->setInformativeText(req.paper_trading ? tr("Paper account.") : tr("This is a LIVE order with real money."));
    box->setDefaultButton(QMessageBox::No);
    box->setEscapeButton(QMessageBox::No);
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->setWindowModality(parent ? Qt::WindowModal : Qt::ApplicationModal);
    const QString id = req.id;
    // finished, not buttonClicked: closing the window counts as No.
    connect(box, &QMessageBox::finished, this, [this, id, box](int) {
        const bool yes = box->clickedButton() == box->button(QMessageBox::Yes);
        resolve(id, yes, yes ? tr("Approved by user") : tr("Declined by user"));
    });
    pending_[id].dialog = box;
    box->open();
}

void ConfirmationService::reject_all(const QString& reason) {
    const QStringList ids = pending_.keys();
    for (const QString& id : ids)
        resolve(id, false, reason);
}

void ConfirmationService::resolve(const QString& id, bool approved, const QString& notes) {
    auto it = pending_.find(id);
    if (it == pending_.end())
        return; // already answered (a dialog closing after reject_all)

    auto entry = it.value();
    pending_.erase(it);
    if (entry.dialog) {
        // Answered some other way (reject_all, a test): take the question off the screen.
        // Erased first, so the dialog's own finished signal finds nothing to answer.
        entry.dialog->disconnect(this);
        entry.dialog->close();
    }

    AuditLogger::instance().log(approved ? AuditAction::ConfirmationApproved : AuditAction::ConfirmationRejected,
                                entry.request.details.value("workflow_id").toString(), {}, {},
                                notes.isEmpty() ? (approved ? "Approved" : "Rejected") : notes, entry.request.details,
                                entry.request.paper_trading);

    entry.callback(approved, notes);

    LOG_INFO("Confirmation", QString("%1: %2").arg(approved ? "Approved" : "Rejected", entry.request.title));
}

} // namespace finterm::workflow

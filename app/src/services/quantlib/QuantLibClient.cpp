// QuantLibClient.cpp — the QUANTLIB screen's calculations, run locally by ql_local/cli.py.

#include "services/quantlib/QuantLibClient.h"

#include "core/logging/Logger.h"
#include "python/PythonRunner.h"

#include <QJsonDocument>
#include <QPointer>

namespace finterm::services {

namespace {
constexpr const char* kScript = "ql_local/cli.py";
constexpr const char* kTag = "QuantLib";
} // namespace

QuantLibClient::QuantLibClient(QObject* parent) : QObject(parent) {}

QuantLibClient& QuantLibClient::instance() {
    static QuantLibClient inst;
    return inst;
}

QuantLibReply QuantLibClient::parse(bool process_ok, const QString& output, const QString& error) {
    QuantLibReply r;
    const QString json = python::extract_json(output);
    const QJsonDocument doc = QJsonDocument::fromJson(json.toUtf8());
    if (!doc.isObject()) {
        // No answer at all: the process died, timed out or printed nothing readable.
        QString why = error.trimmed();
        if (why.isEmpty())
            why = process_ok ? QStringLiteral("no answer") : QStringLiteral("the calculation did not finish");
        const QStringList lines = why.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
        r.error = QStringLiteral("QuantLib: %1").arg(lines.isEmpty() ? why : lines.last().trimmed().left(300));
        return r;
    }
    const QJsonObject obj = doc.object();
    if (!obj.value(QStringLiteral("success")).toBool()) {
        r.error = obj.value(QStringLiteral("error")).toString();
        if (r.error.isEmpty())
            r.error = QStringLiteral("The calculation failed");
        r.input = obj.value(QStringLiteral("error_kind")).toString() == QLatin1String("input");
        return r;
    }
    r.ok = true;
    r.data = obj;
    return r;
}

void QuantLibClient::catalog(QuantLibCallback callback) {
    if (!catalog_.isEmpty()) {
        QuantLibReply r;
        r.ok = true;
        r.data = catalog_;
        callback(r);
        return;
    }
    QPointer<QuantLibClient> self = this;
    python::PythonRunner::instance().run_interactive(
        kScript, {QStringLiteral("catalog")}, [self, callback](python::PythonResult res) {
            QuantLibReply r = parse(res.success, res.output, res.error);
            if (r.ok && self)
                self->catalog_ = r.data;
            if (!r.ok)
                LOG_WARN(kTag, "catalog failed: " + r.error);
            callback(r);
        });
}

void QuantLibClient::call(const QString& endpoint, const QJsonObject& params, QuantLibCallback callback) {
    const QString body = QString::fromUtf8(QJsonDocument(params).toJson(QJsonDocument::Compact));
    python::PythonRunner::instance().run_interactive(
        kScript, {QStringLiteral("run"), endpoint, body}, [endpoint, callback](python::PythonResult res) {
            QuantLibReply r = parse(res.success, res.output, res.error);
            if (!r.ok && !r.input)
                LOG_WARN(kTag, endpoint + ": " + r.error);
            callback(r);
        });
}

} // namespace finterm::services

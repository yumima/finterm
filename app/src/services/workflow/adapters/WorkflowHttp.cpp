#include "services/workflow/adapters/WorkflowHttp.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QStringList>
#include <QUrl>

#include <algorithm>

namespace finterm::workflow {

namespace {

// No answer is not proof the request went nowhere: a timeout can strike after the server took it.
// So a GET may always be asked again; any other method only when the request never left.
bool may_retry(const QString& method, QNetworkReply::NetworkError err) {
    if (method == QLatin1String("GET"))
        return true;
    switch (err) {
    case QNetworkReply::ConnectionRefusedError:
    case QNetworkReply::HostNotFoundError:
    case QNetworkReply::SslHandshakeFailedError:
    case QNetworkReply::ProxyConnectionRefusedError:
    case QNetworkReply::ProxyNotFoundError:
        return true;
    default:
        return false;
    }
}

} // namespace

void send_http(const QString& method_in, const QString& url, const QJsonObject& headers, const QJsonValue& body,
               int timeout_ms, int retries, std::function<void(bool, QJsonValue, QString)> cb) {
    const QString method = method_in.trimmed().toUpper();
    const QUrl qurl(url.trimmed());
    if (!qurl.isValid() || (qurl.scheme() != QLatin1String("http") && qurl.scheme() != QLatin1String("https"))) {
        cb(false, {}, QStringLiteral("URL must start with http:// or https:// (got %1)").arg(url));
        return;
    }
    static const QStringList methods = {"GET", "POST", "PUT", "PATCH", "DELETE"};
    if (!methods.contains(method)) {
        cb(false, {}, QStringLiteral("Unknown method %1").arg(method_in));
        return;
    }
    static QNetworkAccessManager* nam = new QNetworkAccessManager(QCoreApplication::instance());
    QNetworkRequest req(qurl);
    req.setTransferTimeout(std::clamp(timeout_ms, 1000, 300000));
    req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("finterm/") + QCoreApplication::applicationVersion());
    QByteArray payload;
    const bool has_body = method != QLatin1String("GET") && method != QLatin1String("DELETE") && !body.isNull() &&
                          !body.isUndefined();
    if (has_body) {
        payload = body.isString() ? body.toString().toUtf8()
                                  : (body.isArray() ? QJsonDocument(body.toArray()) : QJsonDocument(body.toObject()))
                                        .toJson(QJsonDocument::Compact);
        req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    }
    for (auto it = headers.constBegin(); it != headers.constEnd(); ++it)
        req.setRawHeader(it.key().toUtf8(), it.value().toVariant().toString().toUtf8());
    QNetworkReply* reply = has_body ? nam->sendCustomRequest(req, method.toUtf8(), payload)
                                    : nam->sendCustomRequest(req, method.toUtf8());
    QObject::connect(reply, &QNetworkReply::finished, reply,
                     [reply, method, url, headers, body, timeout_ms, retries, cb = std::move(cb)]() mutable {
                         reply->deleteLater();
                         const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
                         const QByteArray bytes = reply->readAll();
                         if (status == 0) { // no answer
                             if (retries > 0 && may_retry(method, reply->error())) {
                                 send_http(method, url, headers, body, timeout_ms, retries - 1, std::move(cb));
                                 return;
                             }
                             cb(false, {}, QStringLiteral("%1 %2: %3").arg(method, url, reply->errorString()));
                             return;
                         }
                         QJsonParseError pe{};
                         const QJsonDocument doc = QJsonDocument::fromJson(bytes, &pe);
                         const QJsonValue data = pe.error != QJsonParseError::NoError
                                                     ? QJsonValue(QString::fromUtf8(bytes.left(1 << 20)))
                                                     : (doc.isArray() ? QJsonValue(doc.array()) : QJsonValue(doc.object()));
                         if (status < 200 || status >= 300) {
                             cb(false, {},
                                QStringLiteral("%1 %2 answered HTTP %3: %4")
                                    .arg(method, url)
                                    .arg(status)
                                    .arg(QString::fromUtf8(bytes.left(300)).simplified()));
                             return;
                         }
                         cb(true,
                            QJsonObject{{"url", url}, {"method", method}, {"status_code", status}, {"data", data}}, {});
                     });
}

} // namespace finterm::workflow
